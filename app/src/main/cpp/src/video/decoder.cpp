//
// Created by 唐良平 on 7/10/2025.
//

#include "video/decoder.h"
#include "log.h"
#include <string>
#include <chrono>

#define TAG "VideoDecoder"

// 构造函数
VideoDecoder::VideoDecoder() 
    : codec_(nullptr)
    , codec_context_(nullptr)
    , frame_(nullptr)
    , decoder_thread_(nullptr)
    , state_(State::IDLE)
    , should_stop_(false)
    , should_pause_(false)
    , should_flush_(false)
    , video_frame_callback_(nullptr)
    , packet_get_callback_(nullptr)
    , decoded_frame_count_(0)
    , dropped_frame_count_(0) {
    LOGI(TAG, "VideoDecoder created");
}

// 析构函数
VideoDecoder::~VideoDecoder() {
    stop();
    cleanup();
    LOGI(TAG, "VideoDecoder destroyed");
}

// 初始化解码器
bool VideoDecoder::init(AVCodecParameters* codecpar) {
    LOGI(TAG, "Initializing VideoDecoder");
    
    if (codecpar == nullptr) {
        LOGE(TAG, "Codec parameters is null");
        setState(State::ERROR);
        return false;
    }
    
    if (state_ != State::IDLE) {
        LOGW(TAG, "VideoDecoder not in IDLE state");
        return false;
    }
    
    setState(State::PREPARING);
    
    if (!initCodecContext(codecpar)) {
        LOGE(TAG, "Failed to initialize codec context");
        setState(State::ERROR);
        return false;
    }
    
    // 分配解码输出帧
    frame_ = av_frame_alloc();
    if (!frame_) {
        LOGE(TAG, "Failed to allocate frame");
        setState(State::ERROR);
        return false;
    }
    
    setState(State::IDLE);
    LOGI(TAG, "VideoDecoder initialized successfully");
    LOGI(TAG, "Codec: %s, Size: %dx%d, Pixel Format: %d", 
         codec_->name, codec_context_->width, codec_context_->height, codec_context_->pix_fmt);
    
    return true;
}

// 启动解码线程
bool VideoDecoder::start() {
    LOGI(TAG, "Starting VideoDecoder");
    
    if (state_ != State::IDLE) {
        LOGW(TAG, "VideoDecoder not in IDLE state");
        return false;
    }
    
    if (!packet_get_callback_) {
        LOGE(TAG, "Packet get callback not set");
        return false;
    }
    
    should_stop_ = false;
    should_pause_ = false;
    should_flush_ = false;
    
    try {
        decoder_thread_ = std::make_unique<std::thread>(&VideoDecoder::decoderThreadFunc, this);
        setState(State::RUNNING);
        LOGI(TAG, "VideoDecoder started successfully");
        return true;
    } catch (const std::exception& e) {
        LOGE(TAG, "Failed to start decoder thread: %s", e.what());
        setState(State::ERROR);
        return false;
    }
}

// 停止解码线程
void VideoDecoder::stop() {
    LOGI(TAG, "Stopping VideoDecoder");
    
    if (state_ == State::STOPPED || state_ == State::IDLE) {
        LOGW(TAG, "VideoDecoder already stopped");
        return;
    }
    
    should_stop_ = true;
    
    // 唤醒可能在等待的线程
    pause_cv_.notify_all();
    
    // 等待线程结束
    if (decoder_thread_ && decoder_thread_->joinable()) {
        decoder_thread_->join();
        decoder_thread_.reset();
    }
    
    setState(State::STOPPED);
    LOGI(TAG, "VideoDecoder stopped");
}

// 暂停解码
void VideoDecoder::pause() {
    LOGI(TAG, "Pausing VideoDecoder");
    
    if (state_ != State::RUNNING) {
        LOGW(TAG, "VideoDecoder not in RUNNING state");
        return;
    }
    
    should_pause_ = true;
    setState(State::PAUSED);
    LOGI(TAG, "VideoDecoder paused");
}

// 恢复解码
void VideoDecoder::resume() {
    LOGI(TAG, "Resuming VideoDecoder");
    
    if (state_ != State::PAUSED) {
        LOGW(TAG, "VideoDecoder not in PAUSED state");
        return;
    }
    
    should_pause_ = false;
    setState(State::RUNNING);
    pause_cv_.notify_all();
    LOGI(TAG, "VideoDecoder resumed");
}

// 刷新解码器
void VideoDecoder::flush() {
    LOGI(TAG, "Flushing VideoDecoder");
    
    if (state_ == State::IDLE || state_ == State::STOPPED) {
        LOGW(TAG, "VideoDecoder not running, cannot flush");
        return;
    }
    
    should_flush_ = true;
    setState(State::FLUSHING);
    LOGI(TAG, "VideoDecoder flush requested");
}

// 获取当前状态
VideoDecoder::State VideoDecoder::getState() const {
    return state_;
}

// 是否正在运行
bool VideoDecoder::isRunning() const {
    State current_state = state_;
    return current_state == State::RUNNING || current_state == State::PAUSED || current_state == State::FLUSHING;
}

// 设置视频帧输出回调
void VideoDecoder::setVideoFrameCallback(VideoFrameCallback callback) {
    video_frame_callback_ = callback;
    LOGI(TAG, "Video frame callback set");
}

// 设置数据包获取回调
void VideoDecoder::setPacketGetCallback(PacketGetCallback callback) {
    packet_get_callback_ = callback;
    LOGI(TAG, "Packet get callback set");
}

// 获取解码器名称
std::string VideoDecoder::getCodecName() const {
    if (codec_) {
        return std::string(codec_->name);
    }
    return "Unknown";
}

// 获取视频宽度
int VideoDecoder::getWidth() const {
    if (codec_context_) {
        return codec_context_->width;
    }
    return 0;
}

// 获取视频高度
int VideoDecoder::getHeight() const {
    if (codec_context_) {
        return codec_context_->height;
    }
    return 0;
}

// 获取像素格式
AVPixelFormat VideoDecoder::getPixelFormat() const {
    if (codec_context_) {
        return codec_context_->pix_fmt;
    }
    return AV_PIX_FMT_NONE;
}

// 获取已解码帧数
int64_t VideoDecoder::getDecodedFrameCount() const {
    return decoded_frame_count_;
}

// 获取丢弃帧数
int64_t VideoDecoder::getDroppedFrameCount() const {
    return dropped_frame_count_;
}

// 解码线程主函数
void VideoDecoder::decoderThreadFunc() {
    LOGI(TAG, "Decoder thread started");
    
    while (!should_stop_) {
        // 检查暂停状态
        if (should_pause_) {
            std::unique_lock<std::mutex> lock(state_mutex_);
            pause_cv_.wait(lock, [this] { return !should_pause_ || should_stop_; });
            continue;
        }
        
        // 检查刷新状态
        if (should_flush_) {
            LOGI(TAG, "Flushing decoder");
            avcodec_flush_buffers(codec_context_);
            should_flush_ = false;
            setState(State::RUNNING);
            continue;
        }
        
        // 从外部队列获取数据包
        AVPacket* packet = nullptr;
        if (!getPacketFromQueue(&packet)) {
            // 没有数据包可用，短暂休眠避免空转
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        
        // 解码数据包
        if (packet && decodePacket(packet)) {
            // 接收解码后的帧
            receiveFrames();
        }
    }
    
    LOGI(TAG, "Decoder thread finished");
}

// 初始化解码器上下文
bool VideoDecoder::initCodecContext(AVCodecParameters* codecpar) {
    // 查找解码器
    codec_ = avcodec_find_decoder(codecpar->codec_id);
    if (!codec_) {
        LOGE(TAG, "Could not find decoder for codec id: %d", codecpar->codec_id);
        return false;
    }
    
    // 分配解码器上下文
    codec_context_ = avcodec_alloc_context3(codec_);
    if (!codec_context_) {
        LOGE(TAG, "Could not allocate decoder context");
        return false;
    }
    
    // 复制解码器参数
    int ret = avcodec_parameters_to_context(codec_context_, codecpar);
    if (ret < 0) {
        LOGE(TAG, "Could not copy codec parameters to context: %s", av_err2str(ret));
        return false;
    }
    
    // 打开解码器
    ret = avcodec_open2(codec_context_, codec_, nullptr);
    if (ret < 0) {
        LOGE(TAG, "Could not open codec: %s", av_err2str(ret));
        return false;
    }
    
    return true;
}

// 解码单个数据包
bool VideoDecoder::decodePacket(AVPacket* packet) {
    if (!packet || !codec_context_) {
        return false;
    }
    
    // 发送数据包到解码器
    int ret = avcodec_send_packet(codec_context_, packet);
    if (ret < 0) {
        if (ret == AVERROR(EAGAIN)) {
            LOGW(TAG, "Decoder is not ready to accept packet");
        } else if (ret == AVERROR_EOF) {
            LOGI(TAG, "Decoder reached EOF");
        } else {
            LOGE(TAG, "Error sending packet to decoder: %s", av_err2str(ret));
        }
        return false;
    }
    
    return true;
}

// 接收解码后的帧
bool VideoDecoder::receiveFrames() {
    if (!codec_context_ || !frame_) {
        return false;
    }
    
    bool received_frame = false;
    
    while (true) {
        int ret = avcodec_receive_frame(codec_context_, frame_);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            // 需要更多数据包或到达文件末尾
            break;
        } else if (ret < 0) {
            LOGE(TAG, "Error receiving frame from decoder: %s", av_err2str(ret));
            break;
        }
        
        // 成功接收到帧
        received_frame = true;
        decoded_frame_count_++;
        
        // 输出帧给渲染器
        if (video_frame_callback_) {
            video_frame_callback_(frame_);
        }
        
        // 清理帧数据
        av_frame_unref(frame_);
    }
    
    return received_frame;
}

// 清理资源
void VideoDecoder::cleanup() {
    if (frame_) {
        av_frame_free(&frame_);
        frame_ = nullptr;
    }
    
    if (codec_context_) {
        avcodec_close(codec_context_);
        avcodec_free_context(&codec_context_);
        codec_context_ = nullptr;
    }
    
    codec_ = nullptr;
    LOGI(TAG, "VideoDecoder resources cleaned up");
}

// 设置状态
void VideoDecoder::setState(State new_state) {
    state_ = new_state;
    LOGI(TAG, "VideoDecoder state changed to: %d", static_cast<int>(new_state));
}

// 从外部队列获取数据包
bool VideoDecoder::getPacketFromQueue(AVPacket** packet) {
    if (!packet_get_callback_) {
        return false;
    }
    
    return packet_get_callback_(packet);
}


