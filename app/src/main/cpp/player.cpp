//
// Created by 唐良平 on 7/10/2025.
//

#include "player.h"
#include "log.h"

extern "C" {
#include "libavutil/avutil.h"
}

#define TAG "Native Player"

// 构造函数
Player::Player() : currentState(IDLE), nativeSurface(nullptr), 
                   javaVM(nullptr), duration(0.0), currentPosition(0.0),
                   yuvFilePath("/sdcard/test-tlp.yuv") {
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
    packetQueue = std::make_unique<ThreadSafeQueue<AVPacket*>>(100); // 队列大小100
    if (!packetQueue) {
        LOGE(TAG, "Failed to create packet queue");
        return -1;
    }
    LOGI(TAG, "Packet queue created");
    
    // 1.5. 创建YUV帧队列 创建一个大小为100的队列 用于存储解码器输出的YUV帧
    yuvFrameQueue = std::make_unique<ThreadSafeQueue<VideoDecoder::YUVFrame*>>(100); // 队列大小100
    if (!yuvFrameQueue) {
        LOGE(TAG, "Failed to create YUV frame queue");
        return -1;
    }
    LOGI(TAG, "YUV frame queue created");
    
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
    
    // 获取视频流信息
    AVCodecParameters* codecpar = demuxer->getVideoCodecParameters();
    if (!codecpar) {
        LOGE(TAG, "No video stream found");
        return -1;
    }
    
    // 获取视频时长
    duration = static_cast<double>(demuxer->getDurationMs()) / 1000.0;
    LOGI(TAG, "Video duration: %.2f seconds", duration);
    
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
        return this->getPacketFromQueue(packet);
    });
    
    // 设置YUV帧输出回调 修改为将YUV帧放入队列而不是写入文件
    videoDecoder->setYUVFrameCallback([this](const VideoDecoder::YUVFrame& frame) {
        this->onYUVFrame(frame);
    });
    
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

    // 3. 最后启动渲染器 - 开始从YUV队列获取帧并渲染到屏幕
    if (videoRender && !videoRender->start()) {
        LOGE(TAG, "Failed to start video render");
        setState(ERROR);
        return -1;
    }
    if (videoRender) {
        LOGI(TAG, "VideoRender started");
    }
    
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
    
    if (videoRender && videoRender->isRunning()) {
        videoRender->pause();
        LOGI(TAG, "VideoRender paused");
    }
    
    // 短暂等待确保所有线程都进入暂停状态
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    
    // 第二阶段：在线程暂停状态下安全清空队列
    LOGI(TAG, "Phase 2: Clearing queues while threads are paused");
    if (packetQueue) {
        AVPacket* packet = nullptr;
        int packetCount = 0;
        while (packetQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
                packetCount++;
            }
        }
        LOGI(TAG, "Packet queue cleared: %d packets released", packetCount);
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
    
    if (videoRender) {
        videoRender->stop();
        LOGI(TAG, "VideoRender stopped");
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
    
    // 清空数据包队列
    if (packetQueue) {
        AVPacket* packet = nullptr;
        while (packetQueue->tryDequeue(packet)) {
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
    
    // 重置解码器状态
    if (videoDecoder) {
        videoDecoder->reset();
        
        // 设置视频流时间基（用于精确seek的PTS转换）
        if (demuxer) {
            AVRational timeBase = demuxer->getVideoTimeBase();
            videoDecoder->setVideoTimeBase(timeBase);
            LOGI(TAG, "Set decoder time_base: %d/%d", timeBase.num, timeBase.den);
        }
        
        // 设置目标时间戳让解码器进行精确seek
        // 解码器将丢弃PTS小于目标时间戳的所有帧
        videoDecoder->setSeekTargetPts(timestamp_ms);
        LOGI(TAG, "Set decoder seek target: %lld ms", timestamp_ms);
    }
    
    // 重置渲染器时间状态
    if (videoRender) {
        videoRender->resetTiming();
    }
    
    // 5. 更新当前播放位置
    currentPosition = targetTimeSeconds;
    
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
        if (videoRender) {
            videoRender->resume();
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
    if (packet && packetQueue) {
        // 复制数据包
        AVPacket* packetCopy = av_packet_alloc();
        if (packetCopy && av_packet_ref(packetCopy, packet) == 0) {
            putPacketToQueue(packetCopy);
        } else {
            LOGE(TAG, "Failed to copy packet");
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

// 渲染完成回调 在这里更新进度条currentPosition 这里真正代表了渲染的顺序
void Player::onRenderComplete(int64_t pts) {
    // 更新播放位置 - 基于实际渲染的PTS时间戳
    if (pts != AV_NOPTS_VALUE && demuxer) {
        // 使用视频流的时间基来转换PTS为秒
        AVRational timeBase = demuxer->getVideoTimeBase();
        if (timeBase.num > 0 && timeBase.den > 0) {
            // 将PTS转换为秒：PTS * timeBase = 实际时间(秒)
            currentPosition = static_cast<double>(pts) * timeBase.num / timeBase.den;
            LOGD(TAG, "Position updated: %.3fs (PTS: %ld)", currentPosition, (long)pts);
        } else {
            // 如果时间基无效，使用帧率估算（备用方案）
            AVRational frameRate = demuxer->getVideoFrameRate();
            if (frameRate.num > 0 && frameRate.den > 0) {
                double frameDuration = static_cast<double>(frameRate.den) / frameRate.num;
                currentPosition += frameDuration;
                LOGD(TAG, "Position estimated: %.3fs (duration: %.3fs)", currentPosition, frameDuration);
            }
        }
    }
    
    // 渲染完成后的处理，可以用于同步和统计
    // 后续可以添加音视频同步逻辑
}

// 从队列获取数据包
bool Player::getPacketFromQueue(AVPacket** packet) {
    if (!packetQueue) {
        return false;
    }
    
    // 如果播放器已停止或者不在播放状态，不再提供数据包
    if (currentState == STOPPED || currentState == ERROR || currentState == IDLE) {
        return false;
    }
    
    AVPacket* packetItem = nullptr;
    if (packetQueue->tryDequeue(packetItem)) {
        *packet = packetItem;
        return true;
    }
    
    return false;
}

// 向队列添加数据包
void Player::putPacketToQueue(AVPacket* packet) {
    if (!packetQueue || !packet) {
        if (packet) {
            av_packet_free(&packet);
        }
        return;
    }
    
    try {
        // 添加数据包到队列（会自动等待队列有空间）
        packetQueue->enqueue(packet);
    } catch (const std::exception& e) {
        LOGE(TAG, "Error enqueuing packet: %s", e.what());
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
    // 清理组件
    videoRender.reset();
    videoDecoder.reset();
    demuxer.reset();
    packetQueue.reset();
    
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






