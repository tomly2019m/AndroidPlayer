//
// Created by 唐良平 on 7/10/2025.
//

#include "video/decoder.h"
#include "log.h"
#include <string>
#include <chrono>
#include <stdexcept>
#include <thread>

#define TAG "VideoDecoder"

// 构造函数
VideoDecoder::VideoDecoder() 
    : codec_(nullptr)
    , codec_context_(nullptr)
    , frame_(nullptr)
    , yuv_frame_(nullptr)
    , sws_context_(nullptr)
    , yuv_buffer_(nullptr)
    , yuv_buffer_size_(0)
    , target_width_(0)
    , target_height_(0)
    , decoder_thread_(nullptr)
    , state_(State::IDLE)
    , should_stop_(false)
    , should_pause_(false)
    , should_flush_(false)
    , yuv_frame_callback_(nullptr)
    , packet_get_callback_(nullptr)
    , decoded_frame_count_(0)
    , dropped_frame_count_(0)
    , is_seeking_(false)
    , seek_target_pts_ms_(-1)
    , time_base_({0, 1}) {
    LOGI(TAG, "VideoDecoder created");
}

// 析构函数
VideoDecoder::~VideoDecoder() {
    stop();
    cleanup();
    LOGI(TAG, "VideoDecoder destroyed");
}

// 初始化解码器
bool VideoDecoder::init(AVCodecParameters* codecpar, int target_width, int target_height) {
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
    
    // 设置目标尺寸
    target_width_ = target_width > 0 ? target_width : codecpar->width;
    target_height_ = target_height > 0 ? target_height : codecpar->height;

    // 初始化解码器上下文
    if (!initCodecContext(codecpar)) {
        LOGE(TAG, "Failed to initialize codec context");
        setState(State::ERROR);
        return false;
    }
    
    // 保存编解码器参数中的时间基信息（用于精确seek）
    if (codec_context_ && codec_context_->time_base.num > 0 && codec_context_->time_base.den > 0) {
        time_base_ = codec_context_->time_base;
        LOGI(TAG, "Saved time_base from codec context: %d/%d", time_base_.num, time_base_.den);
    } else {
        LOGW(TAG, "Invalid time_base in codec context, using default");
        time_base_ = {1, 25}; // 默认25fps
    }
    
    // 分配解码输出帧
    frame_ = av_frame_alloc();
    if (!frame_) {
        LOGE(TAG, "Failed to allocate frame");
        setState(State::ERROR);
        return false;
    }
    
    // 分配YUV输出帧
    yuv_frame_ = av_frame_alloc();
    if (!yuv_frame_) {
        LOGE(TAG, "Failed to allocate YUV frame");
        setState(State::ERROR);
        return false;
    }
    
    // 初始化图像转换上下文
    if (!initSwsContext()) {
        LOGE(TAG, "Failed to initialize sws context");
        setState(State::ERROR);
        return false;
    }
    
    // 分配YUV缓冲区
    if (!allocateYUVBuffer()) {
        LOGE(TAG, "Failed to allocate YUV buffer");
        setState(State::ERROR);
        return false;
    }
    
    setState(State::IDLE);
    LOGI(TAG, "VideoDecoder initialized successfully");
    LOGI(TAG, "Codec: %s, Original Size: %dx%d, Target Size: %dx%d, Pixel Format: %d", 
         codec_->name, codec_context_->width, codec_context_->height, 
         target_width_, target_height_, codec_context_->pix_fmt);
    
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
        // 创建解码线程
        decoder_thread_ = std::make_unique<std::thread>(&VideoDecoder::decoderThreadFunc, this);
        // 设置状态为运行中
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

    // 通知线程停止
    should_stop_ = true;

    // 唤醒可能正在等待的暂停状态
    if (should_pause_) {
        should_pause_ = false;
        pause_cv_.notify_all();
    }

    // 等待线程结束
    if (decoder_thread_ && decoder_thread_->joinable()) {
        decoder_thread_->join();
        decoder_thread_.reset();
    }
    
    // 设置状态为已停止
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
    
    // 设置刷新标志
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

// 设置YUV帧输出回调
void VideoDecoder::setYUVFrameCallback(YUVFrameCallback callback) {
    yuv_frame_callback_ = callback;
    LOGI(TAG, "YUV frame callback set");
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

// 获取目标宽度
int VideoDecoder::getTargetWidth() const {
    return target_width_;
}

// 获取目标高度
int VideoDecoder::getTargetHeight() const {
    return target_height_;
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
        try {
            // 检查暂停状态
            if (should_pause_) {
                std::unique_lock<std::mutex> lock(state_mutex_);
                pause_cv_.wait(lock, [this] { return !should_pause_ || should_stop_; });
                continue;
            }
            
            // 检查刷新状态
            if (should_flush_) {
                LOGI(TAG, "Flushing decoder");
                // 刷新缓冲区 清空解码器缓冲区
                if (codec_context_) {
                    avcodec_flush_buffers(codec_context_);
                }
                should_flush_ = false;
                setState(State::RUNNING);
                continue;
            }
            
            // 从外部队列获取数据包
            AVPacket* packet = nullptr;

            // 调用回调函数 从外部队列中获取数据包 把获取到的数据包放入packet中
            if (!getPacketFromQueue(&packet)) {
                // 没有数据包可用，短暂休眠避免空转
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                // 在休眠后再次检查停止标志
                if (should_stop_) {
                    LOGI(TAG, "Decoder thread received stop signal during queue wait");
                    break;
                }
                continue;
            }
            
            // 获取到数据包后也检查停止标志
            if (should_stop_) {
                LOGI(TAG, "Decoder thread received stop signal after getting packet");
                if (packet) {
                    av_packet_free(&packet);
                }
                break;
            }
            
            // 解码数据包
            if (packet && decodePacket(packet)) {
                // 接收解码后的帧并转换为YUV
                receiveFrames();
            }
            
            // *** 重要：必须释放数据包内存，避免内存泄漏和崩溃 ***
            if (packet) {
                av_packet_free(&packet);
                packet = nullptr;
            }
        } catch (const std::exception& e) {
            LOGE(TAG, "Exception in decoder thread: %s", e.what());
            // 继续运行，不要因为单个异常而终止整个线程
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } catch (...) {
            LOGE(TAG, "Unknown exception in decoder thread");
            // 继续运行，不要因为异常而终止整个线程
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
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

// 初始化图像转换上下文
bool VideoDecoder::initSwsContext() {
    // 创建转换上下文：将任意格式转换为YUV420P
    sws_context_ = sws_getContext(
        codec_context_->width, codec_context_->height, codec_context_->pix_fmt,
        target_width_, target_height_, AV_PIX_FMT_YUV420P,
        SWS_BILINEAR, nullptr, nullptr, nullptr
    );
    
    if (!sws_context_) {
        LOGE(TAG, "Could not create sws context");
        return false;
    }
    
    LOGI(TAG, "SWS context created: %dx%d (%d) -> %dx%d (YUV420P)", 
         codec_context_->width, codec_context_->height, codec_context_->pix_fmt,
         target_width_, target_height_);
    
    return true;
}

// 分配YUV输出缓冲区 默认YUV420P格式的帧大小和原始视频帧大小一致 如果不设定目标宽高 则使用原始视频宽高
bool VideoDecoder::allocateYUVBuffer() {
    // 计算YUV420P格式所需的缓冲区大小
    yuv_buffer_size_ = av_image_get_buffer_size(AV_PIX_FMT_YUV420P, target_width_, target_height_, 1);
    if (yuv_buffer_size_ < 0) {
        LOGE(TAG, "Could not get buffer size for YUV format");
        return false;
    }
    
    // 分配缓冲区
    yuv_buffer_ = (uint8_t*)av_malloc(yuv_buffer_size_);
    if (!yuv_buffer_) {
        LOGE(TAG, "Could not allocate YUV buffer");
        return false;
    }
    
    // 设置YUV帧的数据指针和行大小
    int ret = av_image_fill_arrays(yuv_frame_->data, yuv_frame_->linesize,
                                   yuv_buffer_, AV_PIX_FMT_YUV420P,
                                   target_width_, target_height_, 1);
    if (ret < 0) {
        LOGE(TAG, "Could not fill arrays for YUV frame: %s", av_err2str(ret));
        return false;
    }
    
    // 设置YUV帧属性
    yuv_frame_->width = target_width_;
    yuv_frame_->height = target_height_;
    yuv_frame_->format = AV_PIX_FMT_YUV420P;
    
    LOGI(TAG, "YUV buffer allocated: %d bytes for %dx%d", yuv_buffer_size_, target_width_, target_height_);
    
    return true;
}

// 解码单个数据包
bool VideoDecoder::decodePacket(AVPacket* packet) {
    // 增强参数验证
    if (!packet || !codec_context_) {
        LOGW(TAG, "Invalid packet or codec context");
        return false;
    }
    
    // 检查数据包的有效性
    if (packet->size <= 0 || !packet->data) {
        LOGW(TAG, "Invalid packet data: size=%d, data=%p", packet->size, packet->data);
        return false;
    }
    
    // 检查解码器状态
    if (state_ != State::RUNNING) {
        LOGW(TAG, "Decoder not in running state: %d", static_cast<int>(state_.load()));
        return false;
    }
    
    // 发送数据包到解码器
    int ret = avcodec_send_packet(codec_context_, packet);
    if (ret < 0) {
        if (ret == AVERROR(EAGAIN)) {
            LOGW(TAG, "Decoder is not ready to accept packet");
        } else if (ret == AVERROR_EOF) {
            LOGI(TAG, "Decoder reached EOF");
        } else if (ret == AVERROR_INVALIDDATA) {
            LOGW(TAG, "Invalid data in packet, skipping");
        } else {
            LOGE(TAG, "Error sending packet to decoder: %s (ret=%d)", av_err2str(ret), ret);
        }
        return false;
    }
    
    return true;
}

// 接收解码后的帧并转换为YUV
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
        
        // 检查是否需要丢弃帧（精确seek逻辑）
        bool should_drop_frame = false;
        if (is_seeking_.load() && seek_target_pts_ms_.load() >= 0) {
            // 将帧的PTS转换为毫秒
            int64_t frame_pts_ms = -1;
            if (frame_->pts != AV_NOPTS_VALUE && time_base_.num > 0 && time_base_.den > 0) {
                frame_pts_ms = av_rescale_q(frame_->pts, time_base_, {1, 1000});
            }
            
            if (frame_pts_ms >= 0 && frame_pts_ms < seek_target_pts_ms_.load()) {
                should_drop_frame = true;
                LOGD(TAG, "Dropping frame: PTS=%lld ms < target=%lld ms", frame_pts_ms, seek_target_pts_ms_.load());
            } else if (frame_pts_ms >= seek_target_pts_ms_.load()) {
                // 已到达目标时间，结束seek模式
                is_seeking_ = false;
                seek_target_pts_ms_ = -1;
                LOGI(TAG, "Reached target PTS, seek completed. Frame PTS: %lld ms", frame_pts_ms);
            }
        }
        
        if (!should_drop_frame) {
            // 转换为YUV格式并输出
            if (convertToYUV(frame_)) {
                // 输出YUV帧给渲染器
                if (yuv_frame_callback_) {
                    YUVFrame yuv_data;
                    yuv_data.y_data = yuv_frame_->data[0];
                    yuv_data.u_data = yuv_frame_->data[1];
                    yuv_data.v_data = yuv_frame_->data[2];
                    yuv_data.y_linesize = yuv_frame_->linesize[0];
                    yuv_data.u_linesize = yuv_frame_->linesize[1];
                    yuv_data.v_linesize = yuv_frame_->linesize[2];
                    yuv_data.width = target_width_;
                    yuv_data.height = target_height_;
                    yuv_data.pts = frame_->pts;
                    
                    yuv_frame_callback_(yuv_data);
                }
            } else {
                dropped_frame_count_++;
                LOGW(TAG, "Failed to convert frame to YUV, frame dropped");
            }
        } else {
            // 丢弃帧（用于精确seek）
            dropped_frame_count_++;
        }
        
        // 清理帧数据
        av_frame_unref(frame_);
    }
    
    return received_frame;
}

// 转换帧格式为YUV420P
bool VideoDecoder::convertToYUV(AVFrame* src_frame) {
    if (!src_frame || !sws_context_ || !yuv_frame_) {
        return false;
    }
    
    // 执行格式转换
    int ret = sws_scale(sws_context_,
                        (const uint8_t* const*)src_frame->data, src_frame->linesize,
                        0, codec_context_->height,
                        yuv_frame_->data, yuv_frame_->linesize);
    
    if (ret < 0) {
        LOGE(TAG, "Error during sws_scale: %s", av_err2str(ret));
        return false;
    }
    
    // 复制时间戳
    yuv_frame_->pts = src_frame->pts;
    
    return true;
}

// 清理资源
void VideoDecoder::cleanup() {
    cleanupSwsContext();
    
    if (yuv_buffer_) {
        av_free(yuv_buffer_);
        yuv_buffer_ = nullptr;
        yuv_buffer_size_ = 0;
    }
    
    if (yuv_frame_) {
        av_frame_free(&yuv_frame_);
        yuv_frame_ = nullptr;
    }
    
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

// 清理转换相关资源
void VideoDecoder::cleanupSwsContext() {
    if (sws_context_) {
        sws_freeContext(sws_context_);
        sws_context_ = nullptr;
        LOGI(TAG, "SWS context freed");
    }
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

// 重置解码器状态（用于seek操作）
void VideoDecoder::reset() {
    LOGI(TAG, "Resetting VideoDecoder for seek operation");
    
    if (state_ == State::IDLE || state_ == State::STOPPED) {
        LOGW(TAG, "VideoDecoder not running, cannot reset");
        return;
    }
    
    // 使用互斥锁确保线程安全
    std::lock_guard<std::mutex> lock(state_mutex_);
    
    // 1. 设置刷新标志，让解码线程在下次循环时执行刷新
    should_flush_ = true;
    
    // 2. 刷新解码器缓冲区（立即执行，确保状态一致性）
    if (codec_context_) {
        avcodec_flush_buffers(codec_context_);
        LOGI(TAG, "Decoder buffers flushed immediately");
    }
    
    // 3. 重置统计计数器
    decoded_frame_count_ = 0;
    dropped_frame_count_ = 0;
    
    // 4. 重置精确seek状态
    is_seeking_ = false;
    seek_target_pts_ms_ = -1;
    
    LOGI(TAG, "VideoDecoder reset completed");
}

// 设置目标时间戳（用于精确seek）
void VideoDecoder::setSeekTargetPts(int64_t target_pts_ms) {
    LOGI(TAG, "Setting seek target PTS: %lld ms", target_pts_ms);
    
    // 使用互斥锁确保线程安全
    std::lock_guard<std::mutex> lock(state_mutex_);
    
    seek_target_pts_ms_ = target_pts_ms;
    is_seeking_ = true;
    
    LOGI(TAG, "Seek target PTS set, decoder will drop frames before %lld ms", target_pts_ms);
}

// 设置视频流时间基（用于精确seek）
void VideoDecoder::setVideoTimeBase(AVRational time_base) {
    LOGI(TAG, "Setting video stream time_base: %d/%d", time_base.num, time_base.den);
    
    // 使用互斥锁确保线程安全
    std::lock_guard<std::mutex> lock(state_mutex_);
    
    time_base_ = time_base;
    
    LOGI(TAG, "Video stream time_base set for accurate seek");
}


