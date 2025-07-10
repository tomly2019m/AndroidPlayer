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
    cleanup();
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
    
    // 创建全局引用
    nativeSurface = env->NewGlobalRef(surface);
    if (nativeSurface == nullptr) {
        LOGE(TAG, "Failed to create global reference for surface");
        return -1;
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
    
    // TODO 设置YUV帧输出回调 目前的回调操作是把YUV帧写入文件 后续修改为写入到渲染缓冲区中
    videoDecoder->setYUVFrameCallback([this](const VideoDecoder::YUVFrame& frame) {
        this->onYUVFrame(frame);
    });
    
    // 4. 初始化YUV输出文件
    if (!initYUVFile()) {
        LOGE(TAG, "Failed to initialize YUV output file");
        return -1;
    }
    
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
        // 从暂停状态恢复播放
        demuxer->resume();
        videoDecoder->resume();
        setState(PLAYING);
        LOGI(TAG, "Resume playing from paused state");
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
    
    // 启动解复用线程
    if (!demuxer->start()) {
        LOGE(TAG, "Failed to start demuxer");
        setState(ERROR);
        return -1;
    }
    
    // 启动解码线程  
    if (!videoDecoder->start()) {
        LOGE(TAG, "Failed to start video decoder");
        setState(ERROR);
        return -1;
    }
    
    setState(PLAYING);
    LOGI(TAG, "Start playing - Demuxer and VideoDecoder threads started");
    
    return 0;
}

// 暂停播放
int Player::pause() {
    LOGI(TAG, "Player::pause() called");
    
    if (currentState != PLAYING) {
        LOGW(TAG, "Player is not playing, cannot pause");
        return -1;
    }
    
    // 暂停解复用和解码
    if (demuxer) {
        demuxer->pause();
    }
    if (videoDecoder) {
        videoDecoder->pause();
    }
    
    setState(PAUSED);
    LOGI(TAG, "Player paused");
    
    return 0;
}

// 停止播放
int Player::stop() {
    LOGI(TAG, "Player::stop() called");
    
    if (currentState == IDLE || currentState == STOPPED) {
        LOGW(TAG, "Player already stopped");
        return 0;
    }
    
    // 停止解码器和解复用器
    if (videoDecoder) {
        videoDecoder->stop();
    }
    if (demuxer) {
        demuxer->stop();
    }
    
    // 清空队列
    if (packetQueue) {
        AVPacket* packet = nullptr;
        // 使用非阻塞方式清空队列
        while (packetQueue->tryDequeue(packet)) {
            if (packet) {
                av_packet_free(&packet);
            }
        }
    }
    
    // 关闭YUV文件
    if (yuvFile.is_open()) {
        yuvFile.close();
        LOGI(TAG, "YUV file closed: %s", yuvFilePath.c_str());
    }
    
    setState(STOPPED);
    currentPosition = 0.0;
    
    LOGI(TAG, "Player stopped");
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
    // 写入YUV数据到文件
    writeYUVFrame(frame);
    
    // 更新播放位置
    if (frame.pts != AV_NOPTS_VALUE && demuxer) {
        // 这里需要根据时间基转换PTS为秒
        // 简化处理，假设每帧递增
        currentPosition += 1.0 / 25.0; // 假设25fps
    }
}

// 从队列获取数据包
bool Player::getPacketFromQueue(AVPacket** packet) {
    if (!packetQueue) {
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
    // 停止所有组件
    stop();
    
    // 清理组件
    videoDecoder.reset();
    demuxer.reset();
    packetQueue.reset();
    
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



