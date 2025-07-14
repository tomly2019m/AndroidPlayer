//
// Created by 唐良平 on 7/10/2025.
//

#include "player.h"
#include "log.h"
#include <algorithm>
#include <cmath>

extern "C" {
#include "libavutil/avutil.h"
}

#define TAG "Native Player"

// 构造函数
Player::Player() : currentState(IDLE), nativeSurface(nullptr), 
                   javaVM(nullptr), duration(0.0), currentPosition(0.0),
                   volume_(1.0f), playback_speed_(1.0f),
                   master_clock_(0.0), video_clock_(0.0), audio_clock_(0.0),
                   sync_initialized_(false), audio_delay_compensation_(0.0), 
                   audio_playback_position_(0.0), preferred_audio_sample_rate_(0),
                   original_audio_sample_rate_(0), current_audio_sample_rate_(0) {
    // 初始化时间基
    video_time_base_ = {0, 0};
    audio_time_base_ = {0, 0};
    video_frame_rate_ = {25, 1}; // 默认25fps
    start_time_ = std::chrono::steady_clock::now();
    LOGI(TAG, "Player created");
}

// 析构函数
Player::~Player() {
    stop();
    LOGI(TAG, "Player destroyed");
}

// 设置数据源
int Player::setDataSource(const std::string& filePath) {
    LOGI(TAG, "setDataSource: %s", filePath.c_str());
    
    if (currentState != IDLE) {
        LOGW(TAG, "Cannot set data source, player not in IDLE state");
        return -1;
    }
    
    dataSource = filePath;
    LOGI(TAG, "Data source set successfully");
    return 0;
}

// 设置渲染表面
int Player::setSurface(JNIEnv* env, jobject surface) {
    LOGI(TAG, "setSurface called");
    
    if (surface == nullptr) {
        LOGW(TAG, "Surface is null");
        return -1;
    }
    
    // 获取JavaVM指针
    if (env->GetJavaVM(&javaVM) != JNI_OK) {
        LOGE(TAG, "Failed to get JavaVM");
        return -1;
    }
    
    // 清理之前的Surface引用
    if (nativeSurface != nullptr) {
        env->DeleteGlobalRef(nativeSurface);
    }
    
    // 创建全局引用
    nativeSurface = env->NewGlobalRef(surface);
    if (nativeSurface == nullptr) {
        LOGE(TAG, "Failed to create global reference for surface");
        return -1;
    }
    
    // 如果VideoRender已经创建且VideoDecoder已经初始化，则立即初始化渲染器
    if (videoRender && videoDecoder && videoDecoder->getWidth() > 0 && videoDecoder->getHeight() > 0) {
        if (!videoRender->init(env, nativeSurface, videoDecoder->getWidth(), videoDecoder->getHeight())) {
            LOGE(TAG, "Failed to initialize video render");
            return -1;
        }
        LOGI(TAG, "Video render initialized after surface set");
        
        // 设置时间基和帧率信息
        if (demuxer) {
            AVRational timeBase = demuxer->getVideoTimeBase();
            AVRational frameRate = demuxer->getVideoFrameRate();
            videoRender->setVideoTiming(timeBase, frameRate);
            LOGI(TAG, "Video timing set after surface - time_base: %d/%d, frame_rate: %d/%d", 
                 timeBase.num, timeBase.den, frameRate.num, frameRate.den);
        }
        
        // 设置初始播放速度
        videoRender->setPlaybackSpeed(playback_speed_.load());
        LOGI(TAG, "Initial video playback speed set after surface: %.2fx", playback_speed_.load());
        
        // 设置回调
        videoRender->setYUVFrameGetCallback([this](VideoRender::YUVFrame** frame) -> bool {
            return this->getYUVFrameFromQueue(frame);
        });
        
        videoRender->setRenderCompleteCallback([this](int64_t pts) {
            this->onRenderComplete(pts);
        });
    }
    
    LOGI(TAG, "Surface set successfully");
    return 0;
}

// 初始化播放器
int Player::initializePlayer() {
    LOGI(TAG, "Initializing player");
    
    if (dataSource.empty()) {
        LOGE(TAG, "Data source not set");
        return -1;
    }
    
    // 1. 创建数据包队列 创建一个大小为100的队列 用于存储解复用器解复用的数据包
    videoPacketQueue = std::make_unique<ThreadSafeQueue<AVPacket*>>(100); // 视频队列大小100
    if (!videoPacketQueue) {
        LOGE(TAG, "Failed to create video packet queue");
        return -1;
    }
    LOGI(TAG, "Video packet queue created");
    
    audioPacketQueue = std::make_unique<ThreadSafeQueue<AVPacket*>>(100); // 音频队列大小100
    if (!audioPacketQueue) {
        LOGE(TAG, "Failed to create audio packet queue");
        return -1;
    }
    LOGI(TAG, "Audio packet queue created");
    
    // 1.5. 创建帧队列 创建一个大小为100的队列 用于存储解码器输出的帧
    yuvFrameQueue = std::make_unique<ThreadSafeQueue<VideoDecoder::YUVFrame*>>(100); // YUV队列大小100
    if (!yuvFrameQueue) {
        LOGE(TAG, "Failed to create YUV frame queue");
        return -1;
    }
    LOGI(TAG, "YUV frame queue created");
    
    // 创建音频环形缓冲区 (1MB容量，足够存储约5秒44.1KHz立体声16位音频)
    audioCircularBuffer = std::make_unique<CircularBuffer>(10 * 1024 * 1024);
    if (!audioCircularBuffer) {
        LOGE(TAG, "Failed to create audio circular buffer");
        return -1;
    }
    LOGI(TAG, "Audio circular buffer created (1MB capacity)");
    
    // 2. 创建并初始化解复用器
    demuxer = std::make_unique<Demuxer>();
    if (!demuxer) {
        LOGE(TAG, "Failed to create demuxer");
        return -1;
    }
    
    // 打开媒体文件
    if (!demuxer->openFile(dataSource)) {
        LOGE(TAG, "Failed to open file: %s", dataSource.c_str());
        return -1;
    }
    
    // 设置视频包回调 具体操作是 把解复用器解复用的数据包放入队列中
    demuxer->setVideoPacketCallback([this](AVPacket* packet) {
        this->onVideoPacket(packet);
    });
    
    // 设置音频包回调 具体操作是 把解复用器解复用的音频数据包放入队列中
    demuxer->setAudioPacketCallback([this](AVPacket* packet) {
        this->onAudioPacket(packet);
    });
    
    // 获取视频流信息
    AVCodecParameters* codecpar = demuxer->getVideoCodecParameters();
    if (!codecpar) {
        LOGE(TAG, "No video stream found");
        return -1;
    }
    
    // 获取视频时长
    duration = static_cast<double>(demuxer->getDurationMs()) / 1000.0;
    LOGI(TAG, "Video duration: %.2f seconds", duration);
    
    // 获取时间基信息用于音视频同步
    video_time_base_ = demuxer->getVideoTimeBase();
    audio_time_base_ = demuxer->getAudioTimeBase();
    video_frame_rate_ = demuxer->getVideoFrameRate();
    LOGI(TAG, "Time bases - Video: %d/%d, Audio: %d/%d", 
         video_time_base_.num, video_time_base_.den,
         audio_time_base_.num, audio_time_base_.den);
    LOGI(TAG, "Video frame rate: %d/%d (%.2f fps)", 
         video_frame_rate_.num, video_frame_rate_.den,
         (double)video_frame_rate_.num / video_frame_rate_.den);
    
    // 3. 创建并初始化视频解码器 创建一个视频解码器 用于解码视频包
    videoDecoder = std::make_unique<VideoDecoder>();
    if (!videoDecoder) {
        LOGE(TAG, "Failed to create video decoder");
        return -1;
    }
    
    // 初始化解码器（使用原始分辨率）
    if (!videoDecoder->init(codecpar)) {
        LOGE(TAG, "Failed to initialize video decoder");
        return -1;
    }
    
    // 设置数据包获取回调 具体操作是 从队列中获取数据包 并放入packet中
    videoDecoder->setPacketGetCallback([this](AVPacket** packet) -> bool {
        return this->getVideoPacketFromQueue(packet);
    });
    
    // 设置YUV帧输出回调 修改为将YUV帧放入队列而不是写入文件
    videoDecoder->setYUVFrameCallback([this](const VideoDecoder::YUVFrame& frame) {
        this->onYUVFrame(frame);
    });
    
    // 3.5. 创建并初始化音频解码器
    AVCodecParameters* audioCodecpar = demuxer->getAudioCodecParameters();
    if (audioCodecpar) {
        audioDecoder = std::make_unique<AudioDecoder>();
        if (!audioDecoder) {
            LOGE(TAG, "Failed to create audio decoder");
            return -1;
        }
        
        // 初始化音频解码器（使用原始音频参数，但强制转换为S16格式）
        int original_sample_rate = audioCodecpar->sample_rate;
        int original_channels = audioCodecpar->channels;
        
        // 保存原始采样率
        original_audio_sample_rate_ = original_sample_rate;
        
        // 确定目标采样率：优先使用用户设置，否则使用原始采样率
        int target_sample_rate = (preferred_audio_sample_rate_ > 0) ? 
                                 preferred_audio_sample_rate_ : original_sample_rate;
        int target_channels = original_channels;
        
        // 确保声道数至少为1，最多为2（立体声）
        if (target_channels < 1) target_channels = 1;
        if (target_channels > 2) target_channels = 2;
        
        // 确保采样率在合理范围内
        if (target_sample_rate < 8000) target_sample_rate = 8000;
        if (target_sample_rate > 96000) target_sample_rate = 48000;
        
        LOGI(TAG, "Audio parameters: Original: %dHz %dch, Target: %dHz %dch Format=S16", 
             original_sample_rate, original_channels, target_sample_rate, target_channels);
        
        if (preferred_audio_sample_rate_ > 0) {
            LOGI(TAG, "Using user-preferred sample rate: %dHz", preferred_audio_sample_rate_);
        } else {
            LOGI(TAG, "Using original sample rate: %dHz", original_sample_rate);
        }
        
        // 总是强制转换为S16格式，确保与AAudio兼容
        if (!audioDecoder->init(audioCodecpar, target_sample_rate, target_channels, AV_SAMPLE_FMT_S16)) {
            LOGE(TAG, "Failed to initialize audio decoder");
            return -1;
        }
        
        // 设置音频数据包获取回调
        audioDecoder->setPacketGetCallback([this](AVPacket** packet) -> bool {
            return this->getAudioPacketFromQueue(packet);
        });
        
        // 设置PCM帧输出回调
        audioDecoder->setPCMFrameCallback([this](const AudioDecoder::PCMFrame& frame) {
            this->onPCMFrame(frame);
        });
        
        // 创建并初始化音频渲染器
        audioRender = std::make_unique<AAudioRender>();
        if (!audioRender) {
            LOGE(TAG, "Failed to create audio render");
            return -1;
        }
        
        // 配置音频渲染器使用动态采样率
        audioRender->configure(target_sample_rate, target_channels, AAUDIO_FORMAT_PCM_I16);
        audioRender->setCallback(audioCallback, this);
        
        // 保存当前实际使用的采样率
        current_audio_sample_rate_ = target_sample_rate;
        
        LOGI(TAG, "Audio decoder and render initialized successfully");
        LOGI(TAG, "Audio info: %dHz, %d channels, Format: %s", 
             audioDecoder->getTargetSampleRate(), 
             audioDecoder->getTargetChannels(),
             audioDecoder->getCodecName().c_str());
    } else {
        LOGW(TAG, "No audio stream found in media file");
    }
    
    // 4. 创建并初始化视频渲染器
    videoRender = std::make_unique<VideoRender>();
    if (!videoRender) {
        LOGE(TAG, "Failed to create video render");
        return -1;
    }
    
    // 如果已经设置了Surface，则初始化渲染器
    if (nativeSurface != nullptr && javaVM != nullptr) {
        JNIEnv* env;
        if (javaVM->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) {
            if (!videoRender->init(env, nativeSurface, videoDecoder->getWidth(), videoDecoder->getHeight())) {
                LOGE(TAG, "Failed to initialize video render");
                return -1;
            }
            LOGI(TAG, "Video render initialized successfully");
            
            // 设置时间基和帧率信息
            AVRational timeBase = demuxer->getVideoTimeBase();
            AVRational frameRate = demuxer->getVideoFrameRate();
            videoRender->setVideoTiming(timeBase, frameRate);
            LOGI(TAG, "Video timing set - time_base: %d/%d, frame_rate: %d/%d", 
                 timeBase.num, timeBase.den, frameRate.num, frameRate.den);
            
            // 设置初始播放速度
            videoRender->setPlaybackSpeed(playback_speed_.load());
            LOGI(TAG, "Initial video playback speed set to: %.2fx", playback_speed_.load());
            
            // 设置YUV帧获取回调 从YUV队列中获取帧进行渲染
            videoRender->setYUVFrameGetCallback([this](VideoRender::YUVFrame** frame) -> bool {
                return this->getYUVFrameFromQueue(frame);
            });
            
            // 设置渲染完成回调
            videoRender->setRenderCompleteCallback([this](int64_t pts) {
                this->onRenderComplete(pts);
            });
        } else {
            LOGE(TAG, "Failed to get JNI environment for render initialization");
            return -1;
        }
    } else {
        LOGW(TAG, "Surface not set, render will be initialized when surface is available");
    }
    
    // 5. 初始化YUV输出文件 (保留但不使用)
//    if (!initYUVFile()) {
//        LOGE(TAG, "Failed to initialize YUV output file");
//        return -1;
//    }
    
    LOGI(TAG, "Player initialized successfully");
    LOGI(TAG, "Video info: %dx%d, Codec: %s", 
         videoDecoder->getWidth(), videoDecoder->getHeight(), 
         videoDecoder->getCodecName().c_str());
    
    return 0;
}

// 开始播放
int Player::play() {
    LOGI(TAG, "Player::play() called");
    
    if (currentState == PLAYING) {
        LOGW(TAG, "Player is already playing");
        return 0;
    }
    
    if (currentState == PAUSED) {
        // 从暂停状态恢复播放 - 按相反顺序恢复：先解码器，然后解复用器，最后渲染器
        // 1. 先恢复解码器 - 开始处理队列中的数据包
        if (videoDecoder) {
            videoDecoder->resume();
            LOGI(TAG, "VideoDecoder resumed");
        }
        if (audioDecoder) {
            audioDecoder->resume();
            LOGI(TAG, "AudioDecoder resumed");
        }
        
        // 2. 然后恢复解复用器 - 开始读取新的数据包
        if (demuxer) {
            demuxer->resume();
            LOGI(TAG, "Demuxer resumed");
        }
        
        // 3. 最后恢复渲染器 - 开始屏幕显示更新
        if (videoRender) {
            videoRender->resume();
            LOGI(TAG, "VideoRender resumed");
        }
        if (audioRender) {
            audioRender->pause(false);
            LOGI(TAG, "AudioRender resumed");
        }
        
        setState(PLAYING);
        LOGI(TAG, "Resume playing in correct order");
        return 0;
    }
    
    // 从IDLE状态开始播放，需要先初始化
    if (currentState == IDLE) {
        if (initializePlayer() != 0) {
            LOGE(TAG, "Failed to initialize player");
            setState(ERROR);
            return -1;
        }
    }
    
    // 按正确顺序启动：先解复用器，然后解码器，最后渲染器
    // 1. 先启动解复用器 - 开始读取数据包填充队列
    if (!demuxer->start()) {
        LOGE(TAG, "Failed to start demuxer");
        setState(ERROR);
        return -1;
    }
    LOGI(TAG, "Demuxer started");

    // 2. 然后启动解码器 - 开始从队列消费数据包并解码
    if (!videoDecoder->start()) {
        LOGE(TAG, "Failed to start video decoder");
        setState(ERROR);
        return -1;
    }
    LOGI(TAG, "VideoDecoder started");
    
    // 2.5. 启动音频解码器（如果存在）
    if (audioDecoder && !audioDecoder->start()) {
        LOGE(TAG, "Failed to start audio decoder");
        setState(ERROR);
        return -1;
    }
    if (audioDecoder) {
        LOGI(TAG, "AudioDecoder started");
    }

    // 等待音频缓冲区先填充，否则会导致音频播放卡顿
    if (audioRender) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    

    // 3. 最后启动渲染器 - 开始从帧队列获取帧并渲染
    if (videoRender && !videoRender->start()) {
        LOGE(TAG, "Failed to start video render");
        setState(ERROR);
        return -1;
    }
    if (videoRender) {
        LOGI(TAG, "VideoRender started");
    }
    
    // 3.5. 启动音频渲染器（如果存在）
    if (audioRender && audioRender->start() != 0) {
        LOGE(TAG, "Failed to start audio render");
        setState(ERROR);
        return -1;
    }
    if (audioRender) {
        // 检查AAudio实际使用的采样率
        int32_t actual_sample_rate = audioRender->getActualSampleRate();
        int32_t actual_channels = audioRender->getActualChannelCount();
        
        if (actual_sample_rate != current_audio_sample_rate_) {
            LOGW(TAG, "AAudio sample rate mismatch: requested=%d, actual=%d", 
                 current_audio_sample_rate_, actual_sample_rate);
            // 更新当前采样率为AAudio实际使用的
            current_audio_sample_rate_ = actual_sample_rate;
        }
        
        LOGI(TAG, "AudioRender started - Final sample rate: %dHz, channels: %d", 
             actual_sample_rate, actual_channels);
    }
    
    // 初始化音视频同步
    initializeSync();
    
    // 初始化音频播放位置
    audio_playback_position_ = 0.0;
    
    setState(PLAYING);
    LOGI(TAG, "All components started successfully - Player is now PLAYING");
    
    return 0;
}

// 暂停播放
int Player::pause() {
    LOGI(TAG, "Player::pause() called");
    
    if (currentState != PLAYING) {
        LOGW(TAG, "Player is not playing, cannot pause");
        return -1;
    }
    
    // 按正确顺序暂停：先渲染器，然后解复用器，最后解码器
    // 1. 先暂停渲染器 - 立即停止屏幕显示更新
    if (videoRender) {
        videoRender->pause();
        LOGI(TAG, "VideoRender paused");
    }
    if (audioRender) {
        audioRender->pause(true);
        LOGI(TAG, "AudioRender paused");
    }
    
    // 2. 然后暂停解复用器 - 停止读取新的数据包
    if (demuxer) {
        demuxer->pause();
        LOGI(TAG, "Demuxer paused");
    }
    
    // 3. 最后暂停解码器 - 停止处理队列中的数据包
    if (videoDecoder) {
        videoDecoder->pause();
        LOGI(TAG, "VideoDecoder paused");
    }
    if (audioDecoder) {
        audioDecoder->pause();
        LOGI(TAG, "AudioDecoder paused");
    }
    
    setState(PAUSED);
    LOGI(TAG, "Player paused in correct order");
    
    return 0;
}

// 停止播放
int Player::stop() {
    LOGI(TAG, "Player::stop() called");
    
    if (currentState == IDLE || currentState == STOPPED) {
        LOGW(TAG, "Player already stopped");
        return 0;
    }
    
    // 优化停止策略：先暂停所有线程，清空队列，再停止所有线程
    
    // 第一阶段：暂停所有线程，让它们停止处理但不销毁
    LOGI(TAG, "Phase 1: Pausing all threads");
    if (demuxer && demuxer->isRunning()) {
        demuxer->pause();
        LOGI(TAG, "Demuxer paused");
    }
    
    if (videoDecoder && videoDecoder->isRunning()) {
        videoDecoder->pause();
        LOGI(TAG, "VideoDecoder paused");
    }
    
    if (audioDecoder && audioDecoder->isRunning()) {
        audioDecoder->pause();
        LOGI(TAG, "AudioDecoder paused");
    }
    
    if (videoRender && videoRender->isRunning()) {
        videoRender->pause();
        LOGI(TAG, "VideoRender paused");
    }
    
    if (audioRender) {
        audioRender->pause(true);
        LOGI(TAG, "AudioRender paused");
    }
    
    // 短暂等待确保所有线程都进入暂停状态
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    
    // 第二阶段：在线程暂停状态下安全清空队列
    LOGI(TAG, "Phase 2: Clearing queues while threads are paused");
    if (videoPacketQueue) {
        AVPacket* packet = nullptr;
        int packetCount = 0;
        while (videoPacketQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
                packetCount++;
            }
        }
        LOGI(TAG, "Video packet queue cleared: %d packets released", packetCount);
    }
    
    if (audioPacketQueue) {
        AVPacket* packet = nullptr;
        int packetCount = 0;
        while (audioPacketQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
                packetCount++;
            }
        }
        LOGI(TAG, "Audio packet queue cleared: %d packets released", packetCount);
    }
    
    if (yuvFrameQueue) {
        VideoDecoder::YUVFrame* frame = nullptr;
        int frameCount = 0;
        while (yuvFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freeYUVFrame(frame);
                frameCount++;
            }
        }
        LOGI(TAG, "YUV frame queue cleared: %d frames released", frameCount);
    }
    
    // 清空音频环形缓冲区
    if (audioCircularBuffer) {
        audioCircularBuffer->clear();
        LOGI(TAG, "Audio circular buffer cleared");
    }
    
    // 第三阶段：停止所有线程
    LOGI(TAG, "Phase 3: Stopping all threads");
    if (demuxer) {
        demuxer->stop();
        LOGI(TAG, "Demuxer stopped");
    }
    
    if (videoDecoder) {
        videoDecoder->stop();
        LOGI(TAG, "VideoDecoder stopped");
    }
    
    if (audioDecoder) {
        audioDecoder->stop();
        LOGI(TAG, "AudioDecoder stopped");
    }
    
    if (videoRender) {
        videoRender->stop();
        LOGI(TAG, "VideoRender stopped");
    }
    
    // 注意：AAudioRender不需要显式停止，会在析构时自动停止
    if (audioRender) {
        LOGI(TAG, "AudioRender will be stopped automatically");
    }
    
    // 关闭YUV文件
//    if (yuvFile.is_open()) {
//        yuvFile.close();
//        LOGI(TAG, "YUV file closed: %s", yuvFilePath.c_str());
//    }
    
    setState(STOPPED);
    currentPosition = 0.0;
    audio_playback_position_ = 0.0;

    // 清理资源
    cleanup();
    LOGI(TAG, "Player stopped");
    return 0;
}

// 跳转到指定位置
int Player::seek(double position) {
    LOGI(TAG, "Player::seek() called - position: %.2f%% (%.2f/1.0)", position * 100, position);
    
    // 检查参数有效性（position应该是百分比：0.0 到 1.0）
    if (position < 0.0 || position > 1.0) {
        LOGE(TAG, "Invalid seek position: %.2f (must be between 0.0 and 1.0)", position);
        return -1;
    }
    
    // 检查播放器状态
    if (currentState == IDLE || currentState == ERROR) {
        LOGE(TAG, "Cannot seek in current state: %d", currentState);
        return -1;
    }
    
    // 将百分比转换为实际时间点
    double targetTimeSeconds = 0.0;
    if (duration > 0.0) {
        targetTimeSeconds = position * duration;
    } else {
        LOGE(TAG, "Cannot seek: duration is unknown (%.2f)", duration);
        return -1;
    }
    
    LOGI(TAG, "Converting position %.2f%% to time %.2f seconds (duration: %.2f)", 
         position * 100, targetTimeSeconds, duration);
    
    // 记录原始状态，以便seek后恢复
    PlayerState originalState = currentState;
    
    // 1. 如果正在播放，先暂停所有组件
    if (originalState == PLAYING) {
        LOGI(TAG, "Pausing components for seek operation");
        
        // 按暂停顺序：渲染器 -> 解复用器 -> 解码器
        if (videoRender) {
            videoRender->pause();
        }
        if (audioRender) {
            audioRender->pause(true);
        }
        if (demuxer) {
            demuxer->pause();
        }
        if (videoDecoder) {
            videoDecoder->pause();
        }
        if (audioDecoder) {
            audioDecoder->pause();
        }
    }
    
    // 2. 清空队列缓冲区
    LOGI(TAG, "Clearing queue buffers");
    
    // 清空视频数据包队列
    if (videoPacketQueue) {
        AVPacket* packet = nullptr;
        while (videoPacketQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
            }
        }
    }
    
    // 清空音频数据包队列
    if (audioPacketQueue) {
        AVPacket* packet = nullptr;
        while (audioPacketQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
            }
        }
    }
    
    // 清空YUV帧队列
    if (yuvFrameQueue) {
        VideoDecoder::YUVFrame* frame = nullptr;
        while (yuvFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freeYUVFrame(frame);
            }
        }
    }
    
    // 清空音频环形缓冲区
    if (audioCircularBuffer) {
        audioCircularBuffer->clear();
    }
    
    // 3. 执行精确文件跳转
    LOGI(TAG, "Performing accurate seek to %.2f seconds", targetTimeSeconds);
    int64_t timestamp_ms = static_cast<int64_t>(targetTimeSeconds * 1000);
    
    // 解复用器只负责简单的seek到关键帧
    if (!demuxer || !demuxer->seek(timestamp_ms)) {
        LOGE(TAG, "Failed to seek to position %.2f seconds", targetTimeSeconds);
        
        // 如果seek失败，尝试恢复原状态
        if (originalState == PLAYING) {
            // 恢复播放
            if (videoDecoder) videoDecoder->resume();
            if (demuxer) demuxer->resume();
            if (videoRender) videoRender->resume();
        }
        return -1;
    }
    
    LOGI(TAG, "Demuxer seek completed to timestamp: %lld ms", timestamp_ms);
    
    // 4. 重置各组件状态并设置精确seek参数
    LOGI(TAG, "Resetting component states and setting seek parameters");
    
    // 重置视频解码器状态
    if (videoDecoder) {
        videoDecoder->reset();
        
        // 设置视频流时间基（用于精确seek的PTS转换）
        if (demuxer) {
            AVRational timeBase = demuxer->getVideoTimeBase();
            videoDecoder->setVideoTimeBase(timeBase);
            LOGI(TAG, "Set video decoder time_base: %d/%d", timeBase.num, timeBase.den);
        }
        
        // 设置目标时间戳让解码器进行精确seek
        // 解码器将丢弃PTS小于目标时间戳的所有帧
        videoDecoder->setSeekTargetPts(timestamp_ms);
        LOGI(TAG, "Set video decoder seek target: %lld ms", timestamp_ms);
    }
    
    // 重置音频解码器状态
    if (audioDecoder) {
        audioDecoder->reset();
        
        // 设置音频流时间基（用于精确seek的PTS转换）
        if (demuxer) {
            AVRational timeBase = demuxer->getAudioTimeBase();
            audioDecoder->setAudioTimeBase(timeBase);
            LOGI(TAG, "Set audio decoder time_base: %d/%d", timeBase.num, timeBase.den);
        }
        
        // 设置目标时间戳让解码器进行精确seek
        // 解码器将丢弃PTS小于目标时间戳的所有帧
        audioDecoder->setSeekTargetPts(timestamp_ms);
        LOGI(TAG, "Set audio decoder seek target: %lld ms", timestamp_ms);
    }
    
    // 重置渲染器时间状态
    if (videoRender) {
        videoRender->resetTiming();
    }
    
    // 刷新音频渲染器缓冲区
    if (audioRender) {
        audioRender->flush();
        LOGI(TAG, "Audio render buffer flushed");
    }
    
    // 5. 更新当前播放位置并重置同步
    currentPosition = targetTimeSeconds;
    audio_playback_position_ = targetTimeSeconds;  // 同步音频播放位置
    
    // 重置同步状态并设置新的开始时间
    resetSync();
    
    // 调整系统时间参考，让它与当前播放位置匹配
    if (sync_initialized_) {
        auto current_time = std::chrono::steady_clock::now();
        auto offset = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::duration<double>(targetTimeSeconds));
        start_time_ = current_time - offset;
        LOGI(TAG, "Sync reset for seek: position=%.3fs, adjusted start_time", targetTimeSeconds);
    }
    
    // 6. 如果原来是播放状态，恢复播放
    if (originalState == PLAYING) {
        LOGI(TAG, "Resuming playback after seek");
        
        // 按恢复顺序：解复用器 -> 解码器 -> 渲染器
        if (demuxer) {
            demuxer->resume();
        }
        if (videoDecoder) {
            videoDecoder->resume();
        }
        if (audioDecoder) {
            audioDecoder->resume();
        }
        if (videoRender) {
            videoRender->resume();
        }
        if (audioRender) {
            audioRender->pause(false);
        }
    }
    
    LOGI(TAG, "Seek completed successfully to position %.2f seconds", targetTimeSeconds);
    return 0;
}

// 获取当前状态
Player::PlayerState Player::getState() const {
    return currentState;
}

// 获取总时长
double Player::getDuration() const {
    return duration;
}

// 获取当前位置
double Player::getPosition() const {
    return currentPosition;
}

// 视频包回调（从解复用器接收数据包）
void Player::onVideoPacket(AVPacket* packet) {
    if (packet && videoPacketQueue) {
        // 复制数据包
        AVPacket* packetCopy = av_packet_alloc();
        if (packetCopy && av_packet_ref(packetCopy, packet) == 0) {
            putVideoPacketToQueue(packetCopy);
        } else {
            LOGE(TAG, "Failed to copy video packet");
            if (packetCopy) {
                av_packet_free(&packetCopy);
            }
        }
    }
}

// 音频包回调（从解复用器接收音频数据包）
void Player::onAudioPacket(AVPacket* packet) {
    if (packet && audioPacketQueue) {
        // 复制数据包
        AVPacket* packetCopy = av_packet_alloc();
        if (packetCopy && av_packet_ref(packetCopy, packet) == 0) {
            putAudioPacketToQueue(packetCopy);
        } else {
            LOGE(TAG, "Failed to copy audio packet");
            if (packetCopy) {
                av_packet_free(&packetCopy);
            }
        }
    }
}

// YUV帧回调（从解码器接收YUV帧）
void Player::onYUVFrame(const VideoDecoder::YUVFrame& frame) {
    // 将YUV帧放入队列供渲染器使用
    VideoDecoder::YUVFrame* frameCopy = copyYUVFrame(frame);
    if (frameCopy) {
        putYUVFrameToQueue(frameCopy);
    }
    
    // 可选：同时写入YUV数据到文件用于调试 (保留但可注释掉)
    // writeYUVFrame(frame);
    
    // 注意：不在这里更新播放位置！
    // 因为这里是解码回调，它会一下子放入很多帧 而不是按时间顺序均匀的放入帧
}

// PCM帧回调（从音频解码器接收PCM帧）
void Player::onPCMFrame(const AudioDecoder::PCMFrame& frame) {
    // 将PCM帧数据写入环形缓冲区供音频渲染器使用
    writePCMDataToBuffer(frame);
    
    // 注意：不在这里更新播放位置！
    // 音频时间同步将在AAudio回调中处理
}

// 渲染完成回调 在这里更新进度条currentPosition 这里真正代表了渲染的顺序
void Player::onRenderComplete(int64_t pts) {
    // 更新视频时钟
    if (pts != AV_NOPTS_VALUE) {
        updateVideoClock(pts);
        
        // 更新播放位置 - 基于实际渲染的PTS时间戳
        double video_time = ptsToSeconds(pts, video_time_base_);
        currentPosition = video_time;
        
        // 每隔几帧输出一次详细信息
        static int render_log_counter = 0;
        if (++render_log_counter % 30 == 0) {  // 每30帧输出一次
            LOGD(TAG, "Video rendered: %.3fs (PTS: %ld)", currentPosition, (long)pts);
            
            // 输出同步状态（音频为主时钟）
            if (sync_initialized_) {
                double audio_pos = audio_playback_position_.load();
                double av_diff = currentPosition - audio_pos;  // V-A，正值表示视频超前
                LOGD(TAG, "Audio Master Sync: A=%.3f V=%.3f diff=%.3f (V-A)", 
                     audio_pos, currentPosition, av_diff);
            }
        }
    }
    
    // 更新主时钟
    updateMasterClock();
}

// 从视频队列获取数据包
bool Player::getVideoPacketFromQueue(AVPacket** packet) {
    if (!videoPacketQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供数据包
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    AVPacket* packetItem = nullptr;
    if (videoPacketQueue->tryDequeue(packetItem)) {
        *packet = packetItem;
        return true;
    }
    
    return false;
}

// 向视频队列添加数据包
void Player::putVideoPacketToQueue(AVPacket* packet) {
    if (!videoPacketQueue || !packet) {
        if (packet) {
            av_packet_free(&packet);
        }
        return;
    }
    
    try {
        // 添加数据包到队列（会自动等待队列有空间）
        videoPacketQueue->enqueue(packet);
    } catch (const std::exception& e) {
        LOGE(TAG, "Error enqueuing video packet: %s", e.what());
        av_packet_free(&packet);
    }
}

// 从音频队列获取数据包
bool Player::getAudioPacketFromQueue(AVPacket** packet) {
    if (!audioPacketQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供数据包
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    AVPacket* packetItem = nullptr;
    if (audioPacketQueue->tryDequeue(packetItem)) {
        *packet = packetItem;
        return true;
    }
    
    return false;
}

// 向音频队列添加数据包
void Player::putAudioPacketToQueue(AVPacket* packet) {
    if (!audioPacketQueue || !packet) {
        if (packet) {
            av_packet_free(&packet);
        }
        return;
    }
    
    try {
        // 添加数据包到队列（会自动等待队列有空间）
        audioPacketQueue->enqueue(packet);
    } catch (const std::exception& e) {
        LOGE(TAG, "Error enqueuing audio packet: %s", e.what());
        av_packet_free(&packet);
    }
}

// 将PCM帧数据写入环形缓冲区
void Player::writePCMDataToBuffer(const AudioDecoder::PCMFrame& frame) {
    if (!audioCircularBuffer || !frame.data || frame.data_size == 0) {
        return;
    }
    
    // 写入PCM数据到环形缓冲区
    size_t written = audioCircularBuffer->write(frame.data, frame.data_size);
    
    if (written != frame.data_size) {
        LOGW(TAG, "Audio buffer overflow: wrote %zu/%zu bytes", written, frame.data_size);
    }
    
    // 更新音频时钟 - 现在使用PCM帧中已经调整好的PTS
    if (frame.pts != AV_NOPTS_VALUE) {
        updateAudioClock(frame.pts);
    }
}

// 从环形缓冲区读取PCM数据
size_t Player::readPCMDataFromBuffer(void* data, size_t size) {
    if (!audioCircularBuffer || !data || size == 0) {
        return 0;
    }
    
    // 从环形缓冲区读取数据
    return audioCircularBuffer->read(data, size);
}

// 清理资源
void Player::cleanup() {
    // 清理视频组件
    videoRender.reset();
    videoDecoder.reset();
    
    // 清理音频组件
    audioRender.reset();
    audioDecoder.reset();
    
    // 清理解复用器
    demuxer.reset();
    
    // 清理视频队列
    videoPacketQueue.reset();
    audioPacketQueue.reset();
    
    // 清理YUV帧队列
    if (yuvFrameQueue) {
        VideoDecoder::YUVFrame* frame = nullptr;
        while (yuvFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freeYUVFrame(frame);
            }
        }
        yuvFrameQueue.reset();
    }
    
    // 清理音频环形缓冲区
    if (audioCircularBuffer) {
        audioCircularBuffer->clear();
        audioCircularBuffer.reset();
    }
    
    // 清理Surface的全局引用
    if (nativeSurface != nullptr && javaVM != nullptr) {
        JNIEnv* env;
        if (javaVM->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) {
            env->DeleteGlobalRef(nativeSurface);
        }
        nativeSurface = nullptr;
    }
    
    LOGI(TAG, "Player resources cleaned up");
}

// 设置播放器状态（私有方法）
void Player::setState(PlayerState state) {
    currentState = state;
    LOGI(TAG, "Player state changed to: %d", state);
}

// 从YUV队列获取帧（支持音频同步）
bool Player::getYUVFrameFromQueue(VideoRender::YUVFrame** frame) {
    if (!yuvFrameQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供帧
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    VideoDecoder::YUVFrame* decoderFrame = nullptr;
    
    // 循环检查帧，实现音频同步
    while (yuvFrameQueue->tryDequeue(decoderFrame)) {
        if (!decoderFrame) {
            continue;
        }
        
        // 获取当前音频时钟作为基准
        double audio_time = audio_playback_position_.load();
        double video_frame_time = ptsToSeconds(decoderFrame->pts, video_time_base_);
        
        // 计算音视频时间差（使用基于视频帧率计算的帧间隔）
        double frame_duration = getVideoFrameDuration();
        double sync_diff = video_frame_time - audio_time + 0.1 + frame_duration;
        LOGD("sync_diff", "%lf", sync_diff);
        

        // 1. 如果视频帧太晚（落后音频超过100ms），丢弃该帧
        if (sync_diff < -0.1) {
            LOGD(TAG, "Dropping very late video frame: V=%.3f A=%.3f diff=%.3f", 
                 video_frame_time, audio_time, sync_diff);
            freeYUVFrame(decoderFrame);
            continue;  // 继续寻找下一帧
        }
        
        // 2. 如果视频帧严重超前音频（超过150ms），适当延迟
        if (sync_diff > 0.02) {
            // 视频严重超前音频，休眠20ms让音频追上
            LOGD(TAG, "Video way ahead by %.3fs, brief pause", sync_diff);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        
        // 其他轻微的同步差异交由VideoRender的时间控制处理
        
        // 5. 在同步范围内，渲染该帧
        *frame = convertToRenderFrame(decoderFrame);
        freeYUVFrame(decoderFrame);
        
        // 每隔几帧输出同步信息
        static int video_sync_log_counter = 0;
        if (++video_sync_log_counter % 60 == 0) {  // 每60帧输出一次
            LOGD(TAG, "Video sync: V=%.3f A=%.3f diff=%.3f", 
                 video_frame_time, audio_time, sync_diff);
        }
        
        return (*frame != nullptr);
    }
    
    return false;
}

// 向YUV队列添加帧
void Player::putYUVFrameToQueue(VideoDecoder::YUVFrame* frame) {
    if (!yuvFrameQueue || !frame) {
        if (frame) {
            freeYUVFrame(frame);
        }
        return;
    }
    
    try {
        // 添加YUV帧到队列（会自动等待队列有空间）
        yuvFrameQueue->enqueue(frame);
    } catch (const std::exception& e) {
        LOGE(TAG, "Error enqueuing YUV frame: %s", e.what());
        freeYUVFrame(frame);
    }
}


// 复制YUV帧
VideoDecoder::YUVFrame* Player::copyYUVFrame(const VideoDecoder::YUVFrame& srcFrame) {
    VideoDecoder::YUVFrame* newFrame = new VideoDecoder::YUVFrame();
    
    // 复制基本信息
    newFrame->width = srcFrame.width;
    newFrame->height = srcFrame.height;
    newFrame->pts = srcFrame.pts;
    newFrame->y_linesize = srcFrame.y_linesize;
    newFrame->u_linesize = srcFrame.u_linesize;
    newFrame->v_linesize = srcFrame.v_linesize;
    
    // 计算所需内存大小
    int y_size = srcFrame.y_linesize * srcFrame.height;
    int u_size = srcFrame.u_linesize * (srcFrame.height / 2);
    int v_size = srcFrame.v_linesize * (srcFrame.height / 2);
    
    // 分配内存
    newFrame->y_data = new uint8_t[y_size];
    newFrame->u_data = new uint8_t[u_size];
    newFrame->v_data = new uint8_t[v_size];
    
    // 复制数据
    memcpy(newFrame->y_data, srcFrame.y_data, y_size);
    memcpy(newFrame->u_data, srcFrame.u_data, u_size);
    memcpy(newFrame->v_data, srcFrame.v_data, v_size);
    
    return newFrame;
}

// 释放YUV帧内存
void Player::freeYUVFrame(VideoDecoder::YUVFrame* frame) {
    if (frame) {
        delete[] frame->y_data;
        delete[] frame->u_data;
        delete[] frame->v_data;
        delete frame;
    }
}

// 转换为渲染帧格式
VideoRender::YUVFrame* Player::convertToRenderFrame(const VideoDecoder::YUVFrame* decoderFrame) {
    if (!decoderFrame) {
        return nullptr;
    }
    
    VideoRender::YUVFrame* renderFrame = new VideoRender::YUVFrame();
    
    // 计算所需内存大小
    int y_size = decoderFrame->y_linesize * decoderFrame->height;
    int u_size = decoderFrame->u_linesize * (decoderFrame->height / 2);
    int v_size = decoderFrame->v_linesize * (decoderFrame->height / 2);
    
    // 为渲染帧分配独立的内存空间
    renderFrame->y_data = new uint8_t[y_size];
    renderFrame->u_data = new uint8_t[u_size];
    renderFrame->v_data = new uint8_t[v_size];
    
    // 复制数据
    memcpy(renderFrame->y_data, decoderFrame->y_data, y_size);
    memcpy(renderFrame->u_data, decoderFrame->u_data, u_size);
    memcpy(renderFrame->v_data, decoderFrame->v_data, v_size);
    
    // 复制属性
    renderFrame->y_linesize = decoderFrame->y_linesize;
    renderFrame->u_linesize = decoderFrame->u_linesize;
    renderFrame->v_linesize = decoderFrame->v_linesize;
    renderFrame->width = decoderFrame->width;
    renderFrame->height = decoderFrame->height;
    renderFrame->pts = decoderFrame->pts;
    
    return renderFrame;
}

// PCM帧复制和释放方法已被环形缓冲区替代

// AAudio回调函数
int Player::audioCallback(AAudioStream* stream, void* userData, void* audioData, int32_t numFrames) {
    Player* player = static_cast<Player*>(userData);
    if (!player) {
        // 填充静音 - 使用默认配置
        memset(audioData, 0, numFrames * 2 * 2); // 默认2声道 * 2字节(S16)
        return 0; // 继续播放
    }
    
    // 计算需要的音频数据大小
    int channels = player->audioDecoder ? player->audioDecoder->getTargetChannels() : 2;
    size_t bytes_needed = numFrames * channels * 2; // 声道数 * 2字节(S16)
    
    // 音频为基准的同步策略 - 音频正常播放，视频来适应音频
    double audio_time = player->audio_playback_position_.load();  // 音频播放位置
    double video_time = player->getPosition();  // 视频时间（基于实际渲染的帧）
    
    // 音频不再调整播放速度，按标准速度播放
    size_t adjusted_bytes = bytes_needed;
    
    // 获取播放速度并进行音频倍速处理
    float playback_speed = player->playback_speed_.load();
    size_t bytes_read = 0;  // 声明bytes_read变量
    
    if (playback_speed == 1.0f) {
        // 正常速度，直接读取
        bytes_read = player->readPCMDataFromBuffer(audioData, bytes_needed);
    } else {
        // 倍速播放，需要进行音频处理
        size_t source_bytes_needed = static_cast<size_t>(bytes_needed * playback_speed);
        
        // 创建临时缓冲区用于存储原始音频数据
        uint8_t* temp_buffer = new uint8_t[source_bytes_needed];
        size_t temp_bytes_read = player->readPCMDataFromBuffer(temp_buffer, source_bytes_needed);
        
        if (temp_bytes_read > 0) {
            // 进行简单的音频重采样（线性插值）
            int16_t* source_samples = reinterpret_cast<int16_t*>(temp_buffer);
            int16_t* output_samples = reinterpret_cast<int16_t*>(audioData);
            
            int source_frame_count = temp_bytes_read / (channels * 2); // S16格式，每帧包含所有声道
            int output_frame_count = bytes_needed / (channels * 2);
            
            // 线性插值重采样（按帧处理，保持声道同步）
            for (int i = 0; i < output_frame_count; i++) {
                float source_index = i * playback_speed;
                int index1 = static_cast<int>(source_index);
                int index2 = index1 + 1;
                
                // 为每个声道进行插值
                for (int ch = 0; ch < channels; ch++) {
                    if (index2 < source_frame_count) {
                        float fraction = source_index - index1;
                        int sample1_idx = index1 * channels + ch;
                        int sample2_idx = index2 * channels + ch;
                        int output_idx = i * channels + ch;
                        
                        output_samples[output_idx] = static_cast<int16_t>(
                            source_samples[sample1_idx] * (1.0f - fraction) + 
                            source_samples[sample2_idx] * fraction
                        );
                    } else if (index1 < source_frame_count) {
                        int sample_idx = index1 * channels + ch;
                        int output_idx = i * channels + ch;
                        output_samples[output_idx] = source_samples[sample_idx];
                    } else {
                        int output_idx = i * channels + ch;
                        output_samples[output_idx] = 0;
                    }
                }
            }
            
            bytes_read = bytes_needed;
        } else {
            bytes_read = 0;
        }
        
        delete[] temp_buffer;
    }
    
    // 定期输出同步信息
    static int sync_log_counter = 0;
    if (++sync_log_counter % 150 == 0) {  // 每150次回调输出一次（约1秒）
        double av_sync_diff = audio_time - video_time;
        LOGD(TAG, "Audio Master Clock: A=%.3f V=%.3f diff=%.3f (A-V)", 
             audio_time, video_time, av_sync_diff);
        
        // 输出缓冲区状态
        if (player->audioCircularBuffer) {
            size_t available = player->audioCircularBuffer->availableRead();
            size_t capacity = player->audioCircularBuffer->capacity();
            double buffer_percentage = (double)available / capacity * 100.0;
            LOGD(TAG, "Audio Buffer: %.1f%% (%zu/%zu bytes)", buffer_percentage, available, capacity);
        }
    }
    
    if (bytes_read == 0) {
        // 没有音频数据，填充静音
        memset(audioData, 0, bytes_needed);
        
        // 输出缓冲区空警告
        static int empty_buffer_count = 0;
        if (++empty_buffer_count % 50 == 0) {
            LOGW(TAG, "Audio buffer empty, filled with silence (count: %d)", empty_buffer_count);
        }
        
        return 0; // 继续播放
    }
    
    // 应用音量控制
    if (player->volume_ < 1.0f) {
        int16_t* samples = static_cast<int16_t*>(audioData);
        int32_t sample_count = bytes_read / 2; // S16格式，每样本2字节
        for (int32_t i = 0; i < sample_count; i++) {
            samples[i] = static_cast<int16_t>(samples[i] * player->volume_);
        }
    }
    
    // 如果读取的数据不够，用静音填充剩余部分
    if (bytes_read < bytes_needed) {
        uint8_t* silence_start = static_cast<uint8_t*>(audioData) + bytes_read;
        memset(silence_start, 0, bytes_needed - bytes_read);
    }
    
    // 精确更新音频播放位置（考虑播放速度）
    if (bytes_read > 0) {
        int sample_rate = player->audioDecoder ? player->audioDecoder->getTargetSampleRate() : 44100;
        
        // 计算实际播放的帧数（标准速度）
        double frames_played = static_cast<double>(bytes_read) / (channels * 2);
        double time_increment = frames_played / static_cast<double>(sample_rate);
        
        // 应用播放速度：倍速播放时，时间推进也要相应加快
        float playback_speed = player->playback_speed_.load();
        double adjusted_time_increment = time_increment * playback_speed;
        
        // 更新音频播放位置（音频为基准时钟）
        player->audio_playback_position_ = player->audio_playback_position_.load() + adjusted_time_increment;
        
        // 同时更新音频时钟，作为主时钟
        player->updateAudioClockFromPlayback(player->audio_playback_position_.load());
        
        // 定期输出倍速信息
        static int speed_log_counter = 0;
        if (++speed_log_counter % 300 == 0) {  // 每300次回调输出一次
            LOGD(TAG, "Audio playback speed: %.2fx, time increment: %.3fs -> %.3fs", 
                 playback_speed, time_increment, adjusted_time_increment);
        }
    }
    
    return 0; // 继续播放
}


// 初始化同步
void Player::initializeSync() {
    master_clock_ = 0.0;
    video_clock_ = 0.0;
    audio_clock_ = 0.0;
    audio_playback_position_ = 0.0;
    start_time_ = std::chrono::steady_clock::now();
    sync_initialized_ = true;
    LOGI(TAG, "Audio-Video sync initialized with improved strategy");
}

// 重置同步状态
void Player::resetSync() {
    if (sync_initialized_) {
        master_clock_ = 0.0;
        video_clock_ = 0.0;
        audio_clock_ = 0.0;
        // 注意：不重置audio_playback_position_，因为它在seek时会被专门设置
        start_time_ = std::chrono::steady_clock::now();
        LOGI(TAG, "Audio-Video sync reset - clocks cleared, start_time updated");
    }
}

// PTS转换为秒
double Player::ptsToSeconds(int64_t pts, AVRational time_base) {
    if (pts == AV_NOPTS_VALUE || time_base.den == 0) {
        return 0.0;
    }
    return static_cast<double>(pts) * time_base.num / time_base.den;
}

// 获取视频帧间隔（秒）
double Player::getVideoFrameDuration() const {
    if (video_frame_rate_.num > 0 && video_frame_rate_.den > 0) {
        // 帧间隔 = 1 / 帧率
        return static_cast<double>(video_frame_rate_.den) / video_frame_rate_.num;
    } else {
        // 如果帧率信息不可用，返回默认值（25fps对应的40ms）
        return 0.04;
    }
}

// 更新主时钟
void Player::updateMasterClock() {
    if (!sync_initialized_) return;
    
    // 音频为基准的主时钟策略
    double audio_time = audio_clock_.load();
    
    // 如果音频时钟有效，使用音频时钟作为主时钟
    if (audio_time > 0.0) {
        master_clock_ = audio_time;
    } else {
        // 音频时钟不可用时，使用系统时间
        auto current_time = std::chrono::steady_clock::now();
        auto elapsed_time = std::chrono::duration_cast<std::chrono::milliseconds>(current_time - start_time_).count();
        master_clock_ = elapsed_time / 1000.0;
    }
}

// 更新视频时钟
void Player::updateVideoClock(int64_t pts) {
    if (!sync_initialized_) return;
    
    double video_time = ptsToSeconds(pts, video_time_base_);
    video_clock_ = video_time;
}

// 更新音频时钟
void Player::updateAudioClock(int64_t pts) {
    if (!sync_initialized_) return;
    
    double audio_time = ptsToSeconds(pts, audio_time_base_);
    audio_clock_ = audio_time;
}

// 基于播放位置更新音频时钟
void Player::updateAudioClockFromPlayback(double playback_position) {
    if (!sync_initialized_) return;
    
    // 直接使用播放位置作为音频时钟
    audio_clock_ = playback_position;
}

// 水印相关方法实现

// 设置水印
int Player::setWatermark(const char* watermark_path, float x, float y, float scale, float alpha) {
    if (!watermark_path || strlen(watermark_path) == 0) {
        LOGE(TAG, "Invalid watermark path");
        return -1;
    }
    
    LOGI(TAG, "Setting watermark: path=%s, pos=(%.2f,%.2f), scale=%.2f, alpha=%.2f",
         watermark_path, x, y, scale, alpha);
    
    // 检查视频渲染器是否存在
    if (!videoRender) {
        LOGE(TAG, "VideoRender not initialized");
        return -2;
    }
    
    // 调用VideoRender的setWatermark方法
    if (!videoRender->setWatermark(watermark_path, x, y, scale, alpha)) {
        LOGE(TAG, "Failed to set watermark in VideoRender");
        return -3;
    }
    
    LOGI(TAG, "Watermark set successfully");
    return 0;
}

// 清除水印
int Player::clearWatermark() {
    LOGI(TAG, "Clearing watermark");
    
    // 检查视频渲染器是否存在
    if (!videoRender) {
        LOGE(TAG, "VideoRender not initialized");
        return -1;
    }
    
    // 调用VideoRender的clearWatermark方法
    videoRender->clearWatermark();
    
    LOGI(TAG, "Watermark cleared successfully");
    return 0;
}

// 播放速度控制方法实现

// 设置播放速度
int Player::setSpeed(float speed) {
    // 限制播放速度范围在0.25x到4.0x之间
    if (speed < 0.25f || speed > 4.0f) {
        LOGE(TAG, "Invalid playback speed: %.2f (must be between 0.25 and 4.0)", speed);
        return -1;
    }
    
    LOGI(TAG, "Setting playback speed to: %.2fx", speed);
    
    // 更新播放速度
    playback_speed_ = speed;
    
    // 如果视频渲染器已经创建，更新其播放速度
    if (videoRender) {
        videoRender->setPlaybackSpeed(speed);
        LOGI(TAG, "Updated video render playback speed to: %.2fx", speed);
    }
    
    LOGI(TAG, "Playback speed set successfully to: %.2fx", speed);
    return 0;
}


// TODO 待解决的问题 如何一边播放一边seek预览
int Player::seekPreview(double position) {
    return 0;
}

// 生成缩略图
bool Player::generateThumbnail(double timeStamp, const std::string& outputPath) {
    LOGI(TAG, "Generating thumbnail at %.2fs to %s", timeStamp, outputPath.c_str());
    
    // 检查当前是否有数据源
    if (dataSource.empty()) {
        LOGE(TAG, "No data source set for thumbnail generation");
        return false;
    }
    
    // 直接使用FFmpeg API进行缩略图生成
    
    // 使用FFmpeg直接读取和解码帧
    bool thumbnailGenerated = false;
    int maxAttempts = 50; // 最多尝试50帧
    int attempts = 0;
    
    // 获取格式上下文用于直接读取
    AVFormatContext* formatContext = nullptr;
    int ret = avformat_open_input(&formatContext, dataSource.c_str(), nullptr, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Failed to open input file for thumbnail: %s", dataSource.c_str());
        return false;
    }
    
    ret = avformat_find_stream_info(formatContext, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Failed to find stream info for thumbnail");
        avformat_close_input(&formatContext);
        return false;
    }
    
    // 找到视频流
    int videoStreamIndex = -1;
    for (unsigned int i = 0; i < formatContext->nb_streams; i++) {
        if (formatContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            videoStreamIndex = i;
            break;
        }
    }
    
    if (videoStreamIndex == -1) {
        LOGE(TAG, "No video stream found for thumbnail");
        avformat_close_input(&formatContext);
        return false;
    }
    
    // 创建解码器
    AVCodecParameters* codecpar = formatContext->streams[videoStreamIndex]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecpar->codec_id);
    if (!codec) {
        LOGE(TAG, "Failed to find decoder for thumbnail");
        avformat_close_input(&formatContext);
        return false;
    }
    
    AVCodecContext* codecContext = avcodec_alloc_context3(codec);
    if (!codecContext) {
        LOGE(TAG, "Failed to allocate codec context for thumbnail");
        avformat_close_input(&formatContext);
        return false;
    }
    
    ret = avcodec_parameters_to_context(codecContext, codecpar);
    if (ret < 0) {
        LOGE(TAG, "Failed to copy codec parameters for thumbnail");
        avcodec_free_context(&codecContext);
        avformat_close_input(&formatContext);
        return false;
    }
    
    ret = avcodec_open2(codecContext, codec, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Failed to open codec for thumbnail");
        avcodec_free_context(&codecContext);
        avformat_close_input(&formatContext);
        return false;
    }
    
    // Seek到目标时间戳
    AVRational timeBase = formatContext->streams[videoStreamIndex]->time_base;
    int64_t seekTarget = av_rescale_q(timeStamp * AV_TIME_BASE, AV_TIME_BASE_Q, timeBase);
    
    ret = av_seek_frame(formatContext, videoStreamIndex, seekTarget, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) {
        LOGW(TAG, "Failed to seek to timestamp %.2f, trying from beginning", timeStamp);
        av_seek_frame(formatContext, videoStreamIndex, 0, AVSEEK_FLAG_BACKWARD);
    }
    
    // 读取和解码帧
    AVPacket* packet = av_packet_alloc();
    while (attempts < maxAttempts && !thumbnailGenerated) {
        ret = av_read_frame(formatContext, packet);
        if (ret < 0) {
            LOGW(TAG, "No more frames available");
            break;
        }
        
        // 只处理视频流的包
        if (packet->stream_index != videoStreamIndex) {
            av_packet_unref(packet);
            continue;
        }
        
        // 发送包到解码器
        ret = avcodec_send_packet(codecContext, packet);
        av_packet_unref(packet);
        
        if (ret < 0) {
            LOGW(TAG, "Error sending packet to decoder: %d", ret);
            attempts++;
            continue;
        }
        
        // 接收解码后的帧
        AVFrame* frame = av_frame_alloc();
        if (!frame) {
            LOGE(TAG, "Failed to allocate frame");
            break;
        }
        
        ret = avcodec_receive_frame(codecContext, frame);
        if (ret == 0) {
            // 成功解码一帧，保存为JPEG
            if (saveFrameAsJPEG(frame, outputPath)) {
                LOGI(TAG, "Thumbnail generated successfully at %.2fs", timeStamp);
                thumbnailGenerated = true;
            } else {
                LOGE(TAG, "Failed to save frame as JPEG");
            }
        } else if (ret == AVERROR(EAGAIN)) {
            // 需要更多输入数据
            LOGD(TAG, "Decoder needs more input data");
        } else {
            LOGW(TAG, "Error receiving frame from decoder: %d", ret);
        }
        
        av_frame_free(&frame);
        attempts++;
    }
    
    // 清理资源
    av_packet_free(&packet);
    avcodec_free_context(&codecContext);
    avformat_close_input(&formatContext);
    
    LOGI(TAG, "Thumbnail generation completed: %s (attempts: %d)", 
         thumbnailGenerated ? "success" : "failed", attempts);
    
    return thumbnailGenerated;
}

// 保存帧为JPEG文件
bool Player::saveFrameAsJPEG(AVFrame* frame, const std::string& outputPath) {
    if (!frame || outputPath.empty()) {
        LOGE(TAG, "Invalid parameters for saveFrameAsJPEG");
        return false;
    }
    
    // 创建输出格式上下文
    AVFormatContext* formatContext = nullptr;
    int ret = avformat_alloc_output_context2(&formatContext, nullptr, "mjpeg", outputPath.c_str());
    if (ret < 0) {
        LOGE(TAG, "Failed to allocate output format context");
        return false;
    }
    
    // 创建视频流
    AVStream* stream = avformat_new_stream(formatContext, nullptr);
    if (!stream) {
        LOGE(TAG, "Failed to create output stream");
        avformat_free_context(formatContext);
        return false;
    }
    
    // 查找MJPEG编码器
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!codec) {
        LOGE(TAG, "MJPEG encoder not found");
        avformat_free_context(formatContext);
        return false;
    }
    
    // 创建编码器上下文
    AVCodecContext* codecContext = avcodec_alloc_context3(codec);
    if (!codecContext) {
        LOGE(TAG, "Failed to allocate codec context");
        avformat_free_context(formatContext);
        return false;
    }
    
    // 设置编码参数
    codecContext->width = frame->width;
    codecContext->height = frame->height;
    codecContext->pix_fmt = AV_PIX_FMT_YUVJ420P; // MJPEG标准格式
    codecContext->time_base = {1, 25}; // 帧率不重要，这里只是单帧
    codecContext->codec_type = AVMEDIA_TYPE_VIDEO;
    
    // 打开编码器
    ret = avcodec_open2(codecContext, codec, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Failed to open encoder");
        avcodec_free_context(&codecContext);
        avformat_free_context(formatContext);
        return false;
    }
    
    // 复制编码器参数到流
    ret = avcodec_parameters_from_context(stream->codecpar, codecContext);
    if (ret < 0) {
        LOGE(TAG, "Failed to copy encoder parameters");
        avcodec_close(codecContext);
        avcodec_free_context(&codecContext);
        avformat_free_context(formatContext);
        return false;
    }
    
    // 打开输出文件
    if (!(formatContext->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&formatContext->pb, outputPath.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0) {
            LOGE(TAG, "Failed to open output file: %s", outputPath.c_str());
            avcodec_close(codecContext);
            avcodec_free_context(&codecContext);
            avformat_free_context(formatContext);
            return false;
        }
    }
    
    // 写文件头
    ret = avformat_write_header(formatContext, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Failed to write header");
        avio_closep(&formatContext->pb);
        avcodec_close(codecContext);
        avcodec_free_context(&codecContext);
        avformat_free_context(formatContext);
        return false;
    }
    
    // 转换像素格式（如果需要）
    AVFrame* convertedFrame = nullptr;
    if (frame->format != AV_PIX_FMT_YUVJ420P) {
        // 需要格式转换，这里简化处理，直接使用原始帧
        // 在实际应用中应该使用swscale进行格式转换
        LOGW(TAG, "Frame format conversion needed but not implemented");
    }
    
    // 编码帧
    ret = avcodec_send_frame(codecContext, frame);
    if (ret < 0) {
        LOGE(TAG, "Error sending frame to encoder");
        av_write_trailer(formatContext);
        avio_closep(&formatContext->pb);
        avcodec_close(codecContext);
        avcodec_free_context(&codecContext);
        avformat_free_context(formatContext);
        return false;
    }
    
    // 接收编码后的包
    AVPacket* packet = av_packet_alloc();
    bool frameEncoded = false;
    
    while (true) {
        ret = avcodec_receive_packet(codecContext, packet);
        if (ret == 0) {
            // 成功编码
            packet->stream_index = stream->index;
            
            // 写入文件
            ret = av_interleaved_write_frame(formatContext, packet);
            if (ret < 0) {
                LOGE(TAG, "Error writing frame");
            } else {
                frameEncoded = true;
            }
            av_packet_unref(packet);
            break;
        } else if (ret == AVERROR(EAGAIN)) {
            // 需要更多输入
            break;
        } else {
            LOGE(TAG, "Error receiving packet from encoder: %d", ret);
            break;
        }
    }
    
    // 写文件尾
    av_write_trailer(formatContext);
    
    // 清理资源
    av_packet_free(&packet);
    avio_closep(&formatContext->pb);
    avcodec_close(codecContext);
    avcodec_free_context(&codecContext);
    avformat_free_context(formatContext);
    
    LOGI(TAG, "JPEG file %s: %s", frameEncoded ? "saved successfully" : "save failed", outputPath.c_str());
    return frameEncoded;
}

