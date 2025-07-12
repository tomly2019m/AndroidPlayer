//
// Created by 唐良平 on 7/10/2025.
//

#include "audio/decoder.h"
#include "log.h"
#include <string>
#include <chrono>

#define TAG "AudioDecoder"

// FFmpeg错误字符串转换
static const char* get_error_string(int errnum) {
    static char error_buffer[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(errnum, error_buffer, sizeof(error_buffer));
    return error_buffer;
}

// 构造函数
AudioDecoder::AudioDecoder() 
    : codec_(nullptr)
    , codec_context_(nullptr)
    , frame_(nullptr)
    , pcm_frame_(nullptr)
    , swr_context_(nullptr)
    , pcm_buffer_(nullptr)
    , pcm_buffer_size_(0)
    , max_samples_per_channel_(0)
    , target_sample_rate_(0)
    , target_channels_(0)
    , target_sample_format_(AV_SAMPLE_FMT_S16)
    , decoder_thread_(nullptr)
    , state_(State::IDLE)
    , should_stop_(false)
    , should_pause_(false)
    , should_flush_(false)
    , pcm_frame_callback_(nullptr)
    , packet_get_callback_(nullptr)
    , decoded_frame_count_(0)
    , dropped_frame_count_(0)
    , seek_target_pts_ms_(0)
    , has_seek_target_(false) {
    
    // 初始化目标声道布局（兼容旧版本FFmpeg）
    target_channel_layout_ = 0;
    
    // 初始化音频时间基
    audio_time_base_ = {0, 0};
    
    DEFAULT_LOGI("AudioDecoder created");
}

// 析构函数
AudioDecoder::~AudioDecoder() {
    stop();
    cleanup();
    DEFAULT_LOGI("AudioDecoder destroyed");
}

// 初始化解码器
bool AudioDecoder::init(AVCodecParameters* codecpar, int target_sample_rate, 
                       int target_channels, AVSampleFormat target_sample_format) {
    DEFAULT_LOGI("Initializing AudioDecoder");
    
    if (codecpar == nullptr) {
        DEFAULT_LOGE("Codec parameters is null");
        setState(State::ERROR);
        return false;
    }
    
    if (state_ != State::IDLE) {
        DEFAULT_LOGW("AudioDecoder not in IDLE state");
        return false;
    }
    
    setState(State::PREPARING);
    
    // 设置目标音频参数
    target_sample_rate_ = target_sample_rate > 0 ? target_sample_rate : codecpar->sample_rate;
    target_channels_ = target_channels > 0 ? target_channels : codecpar->channels;
    target_sample_format_ = target_sample_format;
    
    // 设置目标声道布局（兼容旧版本FFmpeg）
    target_channel_layout_ = av_get_default_channel_layout(target_channels_);

    // 初始化解码器上下文
    if (!initCodecContext(codecpar)) {
        DEFAULT_LOGE("Failed to initialize codec context");
        setState(State::ERROR);
        return false;
    }
    
    // 分配解码输出帧
    frame_ = av_frame_alloc();
    if (!frame_) {
        DEFAULT_LOGE("Failed to allocate frame");
        setState(State::ERROR);
        return false;
    }
    
    // 分配PCM输出帧
    pcm_frame_ = av_frame_alloc();
    if (!pcm_frame_) {
        DEFAULT_LOGE("Failed to allocate PCM frame");
        setState(State::ERROR);
        return false;
    }
    
    // 初始化音频重采样上下文
    if (!initSwrContext()) {
        DEFAULT_LOGE("Failed to initialize swr context");
        setState(State::ERROR);
        return false;
    }
    
    // 分配PCM缓冲区
    if (!allocatePCMBuffer()) {
        DEFAULT_LOGE("Failed to allocate PCM buffer");
        setState(State::ERROR);
        return false;
    }
    
    setState(State::IDLE);
    DEFAULT_LOGI("AudioDecoder initialized successfully");
    DEFAULT_LOGI("Codec: %s, Original: %dHz %dch, Target: %dHz %dch, Sample Format: %s", 
         codec_->name, codec_context_->sample_rate, codec_context_->channels,
         target_sample_rate_, target_channels_, av_get_sample_fmt_name(target_sample_format_));
    
    return true;
}

// 启动解码线程
bool AudioDecoder::start() {
    DEFAULT_LOGI("Starting AudioDecoder");
    
    if (state_ != State::IDLE) {
        DEFAULT_LOGW("AudioDecoder not in IDLE state");
        return false;
    }
    
    if (!packet_get_callback_) {
        DEFAULT_LOGE("Packet get callback not set");
        return false;
    }
    
    should_stop_ = false;
    should_pause_ = false;
    should_flush_ = false;
    
    try {
        // 创建解码线程
        decoder_thread_ = std::make_unique<std::thread>(&AudioDecoder::decoderThreadFunc, this);
        // 设置状态为运行中
        setState(State::RUNNING);
        DEFAULT_LOGI("AudioDecoder started successfully");
        return true;
    } catch (const std::exception& e) {
        DEFAULT_LOGE("Failed to start decoder thread: %s", e.what());
        setState(State::ERROR);
        return false;
    }
}

// 停止解码线程
void AudioDecoder::stop() {
    DEFAULT_LOGI("Stopping AudioDecoder");
    
    if (state_ == State::STOPPED || state_ == State::IDLE) {
        DEFAULT_LOGW("AudioDecoder already stopped");
        return;
    }
    
    // 设置停止标志
    should_stop_ = true;
    
    // 唤醒可能在等待的线程
    pause_cv_.notify_all();
    
    // 等待线程结束
    if (decoder_thread_ && decoder_thread_->joinable()) {
        decoder_thread_->join();
        decoder_thread_.reset();
    }
    
    // 设置状态为已停止
    setState(State::STOPPED);
    DEFAULT_LOGI("AudioDecoder stopped");
}

// 暂停解码
void AudioDecoder::pause() {
    DEFAULT_LOGI("Pausing AudioDecoder");
    
    if (state_ != State::RUNNING) {
        DEFAULT_LOGW("AudioDecoder not in RUNNING state");
        return;
    }
    
    should_pause_ = true;
    setState(State::PAUSED);
    DEFAULT_LOGI("AudioDecoder paused");
}

// 恢复解码
void AudioDecoder::resume() {
    DEFAULT_LOGI("Resuming AudioDecoder");
    
    if (state_ != State::PAUSED) {
        DEFAULT_LOGW("AudioDecoder not in PAUSED state");
        return;
    }
    
    should_pause_ = false;
    setState(State::RUNNING);
    pause_cv_.notify_all();
    DEFAULT_LOGI("AudioDecoder resumed");
}

// 刷新解码器
void AudioDecoder::flush() {
    DEFAULT_LOGI("Flushing AudioDecoder");
    
    if (state_ == State::IDLE || state_ == State::STOPPED) {
        DEFAULT_LOGW("AudioDecoder not in proper state for flushing");
        return;
    }
    
    should_flush_ = true;
    setState(State::FLUSHING);
    DEFAULT_LOGI("AudioDecoder flush requested");
}

// 获取当前状态
AudioDecoder::State AudioDecoder::getState() const {
    return state_.load();
}

// 是否正在运行
bool AudioDecoder::isRunning() const {
    State current_state = getState();
    return current_state == State::RUNNING || current_state == State::PAUSED;
}

// 设置PCM帧输出回调
void AudioDecoder::setPCMFrameCallback(PCMFrameCallback callback) {
    pcm_frame_callback_ = std::move(callback);
    DEFAULT_LOGD("PCM frame callback set");
}

// 设置数据包获取回调
void AudioDecoder::setPacketGetCallback(PacketGetCallback callback) {
    packet_get_callback_ = std::move(callback);
    DEFAULT_LOGD("Packet get callback set");
}

// 获取解码器信息
std::string AudioDecoder::getCodecName() const {
    return codec_ ? codec_->name : "Unknown";
}

int AudioDecoder::getSampleRate() const {
    return codec_context_ ? codec_context_->sample_rate : 0;
}

int AudioDecoder::getChannels() const {
    return codec_context_ ? codec_context_->channels : 0;
}

int AudioDecoder::getTargetSampleRate() const {
    return target_sample_rate_;
}

int AudioDecoder::getTargetChannels() const {
    return target_channels_;
}

AVSampleFormat AudioDecoder::getSampleFormat() const {
    return codec_context_ ? codec_context_->sample_fmt : AV_SAMPLE_FMT_NONE;
}

AVSampleFormat AudioDecoder::getTargetSampleFormat() const {
    return target_sample_format_;
}

// 获取统计信息
int64_t AudioDecoder::getDecodedFrameCount() const {
    return decoded_frame_count_.load();
}

int64_t AudioDecoder::getDroppedFrameCount() const {
    return dropped_frame_count_.load();
}

// 解码线程主函数
void AudioDecoder::decoderThreadFunc() {
    DEFAULT_LOGI("AudioDecoder thread started");
    
    AVPacket* packet = nullptr;
    
    while (!should_stop_) {
        // 处理暂停状态
        if (should_pause_) {
            std::unique_lock<std::mutex> lock(state_mutex_);
            pause_cv_.wait(lock, [this] { return !should_pause_ || should_stop_; });
            if (should_stop_) {
                break;
            }
        }
        
        // 处理刷新状态
        if (should_flush_) {
            if (codec_context_) {
                avcodec_flush_buffers(codec_context_);
            }
            should_flush_ = false;
            setState(State::RUNNING);
            DEFAULT_LOGI("AudioDecoder flushed");
            continue;
        }
        
        // 从队列获取数据包
        if (getPacketFromQueue(&packet)) {
            // 解码数据包
            if (!decodePacket(packet)) {
                DEFAULT_LOGW("Failed to decode audio packet");
                dropped_frame_count_++;
            }
            
            // 释放数据包
            av_packet_free(&packet);
            packet = nullptr;
        } else {
            // 队列为空，短暂休眠
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    
    // 处理缓冲的帧
    if (codec_context_) {
        // 发送空包以获取缓冲的帧
        decodePacket(nullptr);
    }
    
    DEFAULT_LOGI("AudioDecoder thread finished, decoded frames: %lld, dropped frames: %lld",
                decoded_frame_count_.load(), dropped_frame_count_.load());
}

// 初始化解码器上下文
bool AudioDecoder::initCodecContext(AVCodecParameters* codecpar) {
    // 查找解码器
    codec_ = avcodec_find_decoder(codecpar->codec_id);
    if (!codec_) {
        DEFAULT_LOGE("Unsupported audio codec: %d", codecpar->codec_id);
        return false;
    }
    
    // 分配解码器上下文
    codec_context_ = avcodec_alloc_context3(codec_);
    if (!codec_context_) {
        DEFAULT_LOGE("Failed to allocate audio codec context");
        return false;
    }
    
    // 复制编解码器参数
    int ret = avcodec_parameters_to_context(codec_context_, codecpar);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to copy codec parameters: %s", get_error_string(ret));
        return false;
    }
    
    // 打开解码器
    ret = avcodec_open2(codec_context_, codec_, nullptr);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to open audio codec: %s", get_error_string(ret));
        return false;
    }
    
    DEFAULT_LOGI("Audio codec opened: %s", codec_->name);
    return true;
}

// 初始化音频重采样上下文
bool AudioDecoder::initSwrContext() {
    // 总是使用重采样器，确保格式统一和数据安全
    // 这可以避免各种音频格式兼容性问题
    
    // 分配重采样上下文（兼容旧版本FFmpeg）
    swr_context_ = swr_alloc_set_opts(nullptr,
                                     target_channel_layout_, target_sample_format_, target_sample_rate_,
                                     av_get_default_channel_layout(codec_context_->channels), 
                                     codec_context_->sample_fmt, codec_context_->sample_rate,
                                     0, nullptr);
    if (!swr_context_) {
        DEFAULT_LOGE("Failed to allocate swr context");
        return false;
    }
    
    // 初始化重采样上下文
    int ret = swr_init(swr_context_);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to initialize swr context: %s", get_error_string(ret));
        swr_free(&swr_context_);
        return false;
    }
    
    DEFAULT_LOGI("Audio resampler initialized: %dHz %dch -> %dHz %dch",
                codec_context_->sample_rate, codec_context_->channels,
                target_sample_rate_, target_channels_);
    return true;
}

// 分配PCM输出缓冲区
bool AudioDecoder::allocatePCMBuffer() {
    // 计算最大输出采样数
    max_samples_per_channel_ = av_rescale_rnd(
        codec_context_->frame_size ? codec_context_->frame_size : 1024,
        target_sample_rate_, codec_context_->sample_rate, AV_ROUND_UP);
    
    if (max_samples_per_channel_ <= 0) {
        max_samples_per_channel_ = 1024; // 默认值
    }
    
    // 计算缓冲区大小
    pcm_buffer_size_ = av_samples_get_buffer_size(nullptr, target_channels_, 
                                                 max_samples_per_channel_, 
                                                 target_sample_format_, 1);
    if (pcm_buffer_size_ < 0) {
        DEFAULT_LOGE("Failed to calculate PCM buffer size");
        return false;
    }
    
    // 分配缓冲区
    pcm_buffer_ = static_cast<uint8_t*>(av_malloc(pcm_buffer_size_));
    if (!pcm_buffer_) {
        DEFAULT_LOGE("Failed to allocate PCM buffer");
        return false;
    }
    
    DEFAULT_LOGI("PCM buffer allocated: %d bytes, max samples per channel: %d",
                pcm_buffer_size_, max_samples_per_channel_);
    return true;
}

// 解码单个数据包
bool AudioDecoder::decodePacket(AVPacket* packet) {
    // 发送数据包到解码器
    int ret = avcodec_send_packet(codec_context_, packet);
    if (ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
        DEFAULT_LOGE("Failed to send audio packet: %s", get_error_string(ret));
        return false;
    }
    
    // 接收解码后的帧
    return receiveFrames();
}

// 接收解码后的帧并转换为PCM
bool AudioDecoder::receiveFrames() {
    bool success = true;
    
    while (true) {
        int ret = avcodec_receive_frame(codec_context_, frame_);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            // 需要更多输入或已结束
            break;
        } else if (ret < 0) {
            DEFAULT_LOGE("Failed to receive audio frame: %s", get_error_string(ret));
            success = false;
            break;
        }
        
        // 转换为目标PCM格式
        if (!convertToPCM(frame_)) {
            DEFAULT_LOGW("Failed to convert audio frame to PCM");
            dropped_frame_count_++;
            continue;
        }
        
        decoded_frame_count_++;
    }
    
    return success;
}

// 转换帧格式为目标PCM格式
bool AudioDecoder::convertToPCM(AVFrame* src_frame) {
    if (!swr_context_) {
        DEFAULT_LOGE("Resampler context is null");
        return false;
    }
    
    // 精确计算输出采样数，考虑重采样器的内部延迟
    int64_t delay = swr_get_delay(swr_context_, src_frame->sample_rate);
    int64_t in_samples = src_frame->nb_samples;
    
    // 使用更精确的重采样计算
    int out_samples = av_rescale_rnd(delay + in_samples, 
                                    target_sample_rate_, 
                                    src_frame->sample_rate, 
                                    AV_ROUND_ZERO);
    
    if (out_samples > max_samples_per_channel_) {
        DEFAULT_LOGW("Output samples (%d) exceeds buffer capacity (%d)", 
                    out_samples, max_samples_per_channel_);
        out_samples = max_samples_per_channel_;
    }
    
    // 执行重采样
    int converted_samples = swr_convert(swr_context_, &pcm_buffer_, out_samples,
                                       (const uint8_t**)src_frame->data, src_frame->nb_samples);
    if (converted_samples < 0) {
        DEFAULT_LOGE("Failed to convert audio samples: %s", get_error_string(converted_samples));
        return false;
    }
    
    if (converted_samples > 0) {
        // 计算输出数据大小
        int data_size = av_samples_get_buffer_size(nullptr, target_channels_, 
                                                  converted_samples, target_sample_format_, 1);
        
        // 处理PTS并检查seek目标
        int64_t adjusted_pts = src_frame->pts;
        
        // 如果有seek目标，检查是否需要丢弃此帧
        if (has_seek_target_) {
            // 将PTS转换为毫秒
            int64_t pts_ms = 0;
            if (audio_time_base_.den > 0 && adjusted_pts != AV_NOPTS_VALUE) {
                pts_ms = av_rescale_q(adjusted_pts, audio_time_base_, {1, 1000});
            }
            
            // 如果当前帧的PTS小于目标时间戳，丢弃此帧
            if (pts_ms < seek_target_pts_ms_) {
                DEFAULT_LOGD("Dropping audio frame before seek target: pts=%lld ms, target=%lld ms",
                            pts_ms, seek_target_pts_ms_.load());
                dropped_frame_count_++;
                return true; // 返回true表示处理成功，但不输出此帧
            }
            
            // 找到第一个符合条件的帧后，清除seek目标
            has_seek_target_ = false;
            DEFAULT_LOGI("AudioDecoder seek completed at pts=%lld ms (target=%lld ms)", 
                        pts_ms, seek_target_pts_ms_.load());
        }
        
        // 创建PCM帧结构
        PCMFrame pcm_frame;
        pcm_frame.data = pcm_buffer_;
        pcm_frame.data_size = data_size;
        pcm_frame.sample_rate = target_sample_rate_;
        pcm_frame.channels = target_channels_;
        pcm_frame.samples_per_channel = converted_samples;
        pcm_frame.sample_format = target_sample_format_;
        pcm_frame.pts = adjusted_pts;  // 使用调整后的PTS
        
        // 调用回调函数输出PCM帧
        if (pcm_frame_callback_) {
            pcm_frame_callback_(pcm_frame);
        }
        
        DEFAULT_LOGD("Converted audio frame: %d->%d samples, %d bytes, pts=%lld",
                    src_frame->nb_samples, converted_samples, data_size, adjusted_pts);
    }
    
    return true;
}

// 清理资源
void AudioDecoder::cleanup() {
    cleanupSwrContext();
    
    if (pcm_buffer_) {
        av_free(pcm_buffer_);
        pcm_buffer_ = nullptr;
    }
    
    if (pcm_frame_) {
        av_frame_free(&pcm_frame_);
    }
    
    if (frame_) {
        av_frame_free(&frame_);
    }
    
    if (codec_context_) {
        avcodec_free_context(&codec_context_);
    }
    
    // 清理目标声道布局（兼容旧版本FFmpeg）
    target_channel_layout_ = 0;
    
    DEFAULT_LOGD("AudioDecoder cleanup completed");
}

// 清理重采样相关资源
void AudioDecoder::cleanupSwrContext() {
    if (swr_context_) {
        swr_free(&swr_context_);
        swr_context_ = nullptr;
    }
}

// 设置状态
void AudioDecoder::setState(State new_state) {
    State old_state = state_.exchange(new_state);
    if (old_state != new_state) {
        DEFAULT_LOGD("AudioDecoder state changed: %d -> %d", 
                    static_cast<int>(old_state), static_cast<int>(new_state));
    }
}

// 从外部队列获取数据包
bool AudioDecoder::getPacketFromQueue(AVPacket** packet) {
    if (!packet_get_callback_) {
        return false;
    }
    return packet_get_callback_(packet);
}

// 重置解码器状态（用于seek操作）
void AudioDecoder::reset() {
    DEFAULT_LOGI("Resetting AudioDecoder for seek operation");
    
    // 刷新解码器缓冲区
    if (codec_context_) {
        avcodec_flush_buffers(codec_context_);
    }
    
    // 重置重采样器状态
    if (swr_context_) {
        // 重新初始化重采样器以清理内部状态
        swr_close(swr_context_);
        int ret = swr_init(swr_context_);
        if (ret < 0) {
            DEFAULT_LOGE("Failed to reinitialize swr context after reset: %s", get_error_string(ret));
        }
    }
    
    // 清除seek目标
    has_seek_target_ = false;
    seek_target_pts_ms_ = 0;
    
    DEFAULT_LOGI("AudioDecoder reset completed");
}

// 设置seek目标时间戳（毫秒）
void AudioDecoder::setSeekTargetPts(int64_t target_pts_ms) {
    seek_target_pts_ms_ = target_pts_ms;
    has_seek_target_ = true;
    DEFAULT_LOGI("AudioDecoder seek target set to: %lld ms", target_pts_ms);
}

// 设置音频时间基（用于PTS转换）
void AudioDecoder::setAudioTimeBase(AVRational time_base) {
    audio_time_base_ = time_base;
    DEFAULT_LOGI("AudioDecoder time base set to: %d/%d", time_base.num, time_base.den);
}
