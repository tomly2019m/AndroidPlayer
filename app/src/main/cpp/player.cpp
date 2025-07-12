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
                   volume_(1.0f), yuvFilePath("/sdcard/test-tlp.yuv"),
                   master_clock_(0.0), video_clock_(0.0), audio_clock_(0.0),
                   sync_initialized_(false) {
    // 初始化时间基
    video_time_base_ = {0, 0};
    audio_time_base_ = {0, 0};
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
    
    pcmFrameQueue = std::make_unique<ThreadSafeQueue<AudioDecoder::PCMFrame*>>(100); // PCM队列大小100
    if (!pcmFrameQueue) {
        LOGE(TAG, "Failed to create PCM frame queue");
        return -1;
    }
    LOGI(TAG, "PCM frame queue created");
    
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
    LOGI(TAG, "Time bases - Video: %d/%d, Audio: %d/%d", 
         video_time_base_.num, video_time_base_.den,
         audio_time_base_.num, audio_time_base_.den);
    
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
        
        // 初始化音频解码器（目标格式：44100Hz, 2声道, S16）
        if (!audioDecoder->init(audioCodecpar, 44100, 2, AV_SAMPLE_FMT_S16)) {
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
        
        // 配置音频渲染器
        audioRender->configure(44100, 2, AAUDIO_FORMAT_PCM_I16);
        audioRender->setCallback(audioCallback, this);
        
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
        LOGI(TAG, "AudioRender started");
    }
    
    // 初始化音视频同步
    initializeSync();
    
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
    
    if (pcmFrameQueue) {
        AudioDecoder::PCMFrame* frame = nullptr;
        int frameCount = 0;
        while (pcmFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freePCMFrame(frame);
                frameCount++;
            }
        }
        LOGI(TAG, "PCM frame queue cleared: %d frames released", frameCount);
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
        if (demuxer) {
            demuxer->pause();
        }
        if (videoDecoder) {
            videoDecoder->pause();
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
    
    // 清空PCM帧队列
    if (pcmFrameQueue) {
        AudioDecoder::PCMFrame* frame = nullptr;
        while (pcmFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freePCMFrame(frame);
            }
        }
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
        // 注意：如果AudioDecoder也有类似的reset方法，需要调用
        // audioDecoder->reset();
        LOGI(TAG, "Audio decoder reset (if supported)");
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
    resetSync();
    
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
    // 将PCM帧放入队列供音频渲染器使用
    AudioDecoder::PCMFrame* frameCopy = copyPCMFrame(frame);
    if (frameCopy) {
        putPCMFrameToQueue(frameCopy);
    }
    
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
        LOGD(TAG, "Position updated: %.3fs (Video PTS: %ld)", currentPosition, (long)pts);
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

// 初始化YUV输出文件
bool Player::initYUVFile() {
    yuvFile.open(yuvFilePath, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!yuvFile.is_open()) {
        LOGE(TAG, "Failed to open YUV output file: %s", yuvFilePath.c_str());
        return false;
    }
    
    LOGI(TAG, "YUV output file opened: %s", yuvFilePath.c_str());
    return true;
}

// 写入YUV帧到文件
void Player::writeYUVFrame(const VideoDecoder::YUVFrame& frame) {
    if (!yuvFile.is_open()) {
        return;
    }
    
    // 写入Y分量
    for (int i = 0; i < frame.height; i++) {
        yuvFile.write(reinterpret_cast<const char*>(frame.y_data + i * frame.y_linesize), frame.width);
    }
    
    // 写入U分量 (YUV420P格式，U和V的尺寸是Y的1/4)
    int uv_width = frame.width / 2;
    int uv_height = frame.height / 2;
    for (int i = 0; i < uv_height; i++) {
        yuvFile.write(reinterpret_cast<const char*>(frame.u_data + i * frame.u_linesize), uv_width);
    }
    
    // 写入V分量
    for (int i = 0; i < uv_height; i++) {
        yuvFile.write(reinterpret_cast<const char*>(frame.v_data + i * frame.v_linesize), uv_width);
    }
    
    // 刷新文件缓冲区
    yuvFile.flush();
    
    // 每100帧输出一次日志
    static int frameCount = 0;
    frameCount++;
    if (frameCount % 100 == 0) {
        LOGI(TAG, "Written %d frames to YUV file", frameCount);
    }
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
    
    // 清理PCM帧队列
    if (pcmFrameQueue) {
        AudioDecoder::PCMFrame* frame = nullptr;
        while (pcmFrameQueue->tryDequeue(frame)) {
            if (frame) {
                freePCMFrame(frame);
            }
        }
        pcmFrameQueue.reset();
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

// 从YUV队列获取帧
bool Player::getYUVFrameFromQueue(VideoRender::YUVFrame** frame) {
    if (!yuvFrameQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供帧
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    VideoDecoder::YUVFrame* decoderFrame = nullptr;
    if (yuvFrameQueue->tryDequeue(decoderFrame)) {
        // 将解码器帧格式转换为渲染器帧格式
        *frame = convertToRenderFrame(decoderFrame);
        // 释放原始解码器帧
        freeYUVFrame(decoderFrame);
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

// 从PCM队列获取帧
bool Player::getPCMFrameFromQueue(AudioDecoder::PCMFrame** frame) {
    if (!pcmFrameQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供帧
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    AudioDecoder::PCMFrame* frameItem = nullptr;
    if (pcmFrameQueue->tryDequeue(frameItem)) {
        *frame = frameItem;
        return true;
    }
    
    return false;
}

// 向PCM队列添加帧
void Player::putPCMFrameToQueue(AudioDecoder::PCMFrame* frame) {
    if (!pcmFrameQueue || !frame) {
        if (frame) {
            freePCMFrame(frame);
        }
        return;
    }
    
    try {
        // 添加PCM帧到队列（会自动等待队列有空间）
        pcmFrameQueue->enqueue(frame);
    } catch (const std::exception& e) {
        LOGE(TAG, "Error enqueuing PCM frame: %s", e.what());
        freePCMFrame(frame);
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

// 复制PCM帧
AudioDecoder::PCMFrame* Player::copyPCMFrame(const AudioDecoder::PCMFrame& srcFrame) {
    AudioDecoder::PCMFrame* newFrame = new AudioDecoder::PCMFrame();
    
    // 复制基本信息
    newFrame->sample_rate = srcFrame.sample_rate;
    newFrame->channels = srcFrame.channels;
    newFrame->samples_per_channel = srcFrame.samples_per_channel;
    newFrame->sample_format = srcFrame.sample_format;
    newFrame->pts = srcFrame.pts;
    newFrame->data_size = srcFrame.data_size;
    
    // 分配内存并复制数据
    if (srcFrame.data && srcFrame.data_size > 0) {
        newFrame->data = new uint8_t[srcFrame.data_size];
        memcpy(newFrame->data, srcFrame.data, srcFrame.data_size);
    } else {
        newFrame->data = nullptr;
    }
    
    return newFrame;
}

// 释放PCM帧内存
void Player::freePCMFrame(AudioDecoder::PCMFrame* frame) {
    if (frame) {
        delete[] frame->data;
        delete frame;
    }
}

// AAudio回调函数
int Player::audioCallback(AAudioStream* stream, void* userData, void* audioData, int32_t numFrames) {
    Player* player = static_cast<Player*>(userData);
    if (!player) {
        // 填充静音
        memset(audioData, 0, numFrames * 2 * 2); // 2声道 * 2字节(S16)
        return 0; // 继续播放
    }
    
    // 获取PCM帧
    AudioDecoder::PCMFrame* frame = nullptr;
    if (!player->getPCMFrameFromQueue(&frame) || !frame) {
        // 没有音频数据，填充静音
        memset(audioData, 0, numFrames * 2 * 2); // 2声道 * 2字节(S16)
        return 0; // 继续播放
    }
    
    // 更新音频时钟
    if (frame->pts != AV_NOPTS_VALUE) {
        player->updateAudioClock(frame->pts);
    }
    
    // 检查音视频同步
    double clock_diff = player->getClockDiff();
    if (abs(clock_diff) > 0.1) { // 100ms的同步阈值
        LOGD(TAG, "Audio-Video sync diff: %.3fs (Audio PTS: %ld)", clock_diff, (long)frame->pts);
        
        if (clock_diff > 0.1) {
            // 音频超前，需要等待视频
            player->freePCMFrame(frame);
            memset(audioData, 0, numFrames * 2 * 2);
            return 0;
        }
        // 音频滞后的情况由视频处理（丢帧）
    }
    
    // 计算需要复制的数据大小
    int32_t samples_needed = numFrames * 2; // 2声道
    int32_t samples_available = frame->samples_per_channel * frame->channels;
    int32_t samples_to_copy = std::min(samples_needed, samples_available);
    int32_t bytes_to_copy = samples_to_copy * 2; // S16格式，每样本2字节
    
    // 复制音频数据
    if (frame->data && bytes_to_copy > 0) {
        memcpy(audioData, frame->data, bytes_to_copy);
        
        // 应用音量控制
        if (player->volume_ < 1.0f) {
            int16_t* samples = static_cast<int16_t*>(audioData);
            for (int32_t i = 0; i < samples_to_copy; i++) {
                samples[i] = static_cast<int16_t>(samples[i] * player->volume_);
            }
        }
        
        // 如果数据不够，用静音填充剩余部分
        if (bytes_to_copy < numFrames * 2 * 2) {
            uint8_t* silence_start = static_cast<uint8_t*>(audioData) + bytes_to_copy;
            memset(silence_start, 0, numFrames * 2 * 2 - bytes_to_copy);
        }
    } else {
        // 没有有效数据，填充静音
        memset(audioData, 0, numFrames * 2 * 2);
    }
    
    // 释放PCM帧
    player->freePCMFrame(frame);
    
    return 0; // 继续播放
}

// 音量控制方法
void Player::setVolume(float volume) {
    volume_ = std::max(0.0f, std::min(1.0f, volume));
    LOGI(TAG, "Volume set to: %.2f", volume_);
}

float Player::getVolume() const {
    return volume_;
}

// 音视频同步方法实现

// 初始化同步
void Player::initializeSync() {
    master_clock_ = 0.0;
    video_clock_ = 0.0;
    audio_clock_ = 0.0;
    start_time_ = std::chrono::steady_clock::now();
    sync_initialized_ = true;
    LOGI(TAG, "Audio-Video sync initialized");
}

// 重置同步状态
void Player::resetSync() {
    if (sync_initialized_) {
        master_clock_ = 0.0;
        video_clock_ = 0.0;
        audio_clock_ = 0.0;
        start_time_ = std::chrono::steady_clock::now();
        LOGI(TAG, "Audio-Video sync reset");
    }
}

// PTS转换为秒
double Player::ptsToSeconds(int64_t pts, AVRational time_base) {
    if (pts == AV_NOPTS_VALUE || time_base.den == 0) {
        return 0.0;
    }
    return static_cast<double>(pts) * time_base.num / time_base.den;
}

// 更新主时钟
void Player::updateMasterClock() {
    if (!sync_initialized_) return;
    
    // 使用视频时钟作为主时钟
    master_clock_ = video_clock_.load();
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

// 获取音视频时间差
double Player::getClockDiff() {
    if (!sync_initialized_) return 0.0;
    
    // 返回音频时钟与视频时钟的差值
    // 正值表示音频超前，负值表示音频滞后
    return audio_clock_.load() - video_clock_.load();
}

// 是否应该丢弃视频帧
bool Player::shouldDropVideoFrame(int64_t video_pts) {
    if (!sync_initialized_) return false;
    
    double video_time = ptsToSeconds(video_pts, video_time_base_);
    double audio_time = audio_clock_.load();
    
    // 如果视频滞后音频超过100ms，丢弃该帧
    if (audio_time - video_time > 0.1) {
        LOGD(TAG, "Dropping video frame: video_time=%.3f, audio_time=%.3f", video_time, audio_time);
        return true;
    }
    
    return false;
}

// 音频同步到视频
void Player::syncAudioToVideo() {
    // 这个方法可以用于更精细的同步控制
    // 当前实现在AAudio回调中处理
}






