//
// Created by 唐良平 on 7/10/2025.
// 解复用器类 - 负责从媒体文件中解复用视频和音频包
// 运行在独立线程中，持续读取视频和音频包并通过回调函数分发
//

#include "demuxer/demuxer.h"
#include "log.h"
#include <chrono>

// FFmpeg错误字符串转换兼容性处理
static const char* get_error_string(int errnum) {
    static char error_buffer[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(errnum, error_buffer, sizeof(error_buffer));
    return error_buffer;
}

// 初始化Demuxer
Demuxer::Demuxer()
    : format_context_(nullptr)
    , video_stream_index_(-1)
    , audio_stream_index_(-1)
    , state_(State::IDLE)
    , should_stop_(false)
    , should_pause_(false)
    , video_packet_callback_(nullptr)
    , audio_packet_callback_(nullptr) {
    DEFAULT_LOGD("Demuxer created");
}

Demuxer::~Demuxer() {
    stop();
    closeFile();
    DEFAULT_LOGD("Demuxer destroyed");
}

bool Demuxer::openFile(const std::string& file_path) {
    if (getState() != State::IDLE) {
        DEFAULT_LOGE("Cannot open file when demuxer is not in IDLE state");
        return false;
    }

    // 打开文件 设置状态为准备中
    setState(State::PREPARING);
    
    file_path_ = file_path;
    
    // 初始化格式上下文
    if (!initFormatContext()) {
        setState(State::ERROR);
        return false;
    }
    
    // 查找视频流
    if (!findVideoStream()) {
        DEFAULT_LOGW("No video stream found in file");
    }
    
    // 查找音频流
    if (!findAudioStream()) {
        DEFAULT_LOGW("No audio stream found in file");
    }
    
    // 检查是否至少有一个流（视频或音频）
    if (video_stream_index_ == -1 && audio_stream_index_ == -1) {
        DEFAULT_LOGE("No valid video or audio stream found in file");
        setState(State::ERROR);
        cleanup();
        return false;
    }
    
    // 设置状态为空闲
    setState(State::IDLE);
    DEFAULT_LOGI("Successfully opened file: %s", file_path.c_str());
    return true;
}

void Demuxer::closeFile() {
    // 停止解复用器
    stop();
    // 清理资源
    cleanup();
    file_path_.clear();
    video_stream_index_ = -1;
    audio_stream_index_ = -1;
    setState(State::IDLE);
    DEFAULT_LOGI("File closed");
}

// 启动解复用器 启动一个独立的线程 持续读取视频包并放入队列缓冲器
bool Demuxer::start() {

    // 状态检查
    if (format_context_ == nullptr || (video_stream_index_ == -1 && audio_stream_index_ == -1)) {
        DEFAULT_LOGE("Cannot start demuxer: no file opened or no valid streams found");
        return false;
    }
    
    if (getState() != State::IDLE) {
        DEFAULT_LOGE("Cannot start demuxer when not in IDLE state");
        return false;
    }
    
    // 初始化停止和暂停标志
    should_stop_ = false;
    should_pause_ = false;
    
    try {
        // 创建解复用线程 并设置状态为运行中
        demuxer_thread_ = std::make_unique<std::thread>(&Demuxer::demuxerThreadFunc, this);
        setState(State::RUNNING);
        DEFAULT_LOGI("Demuxer thread started");
        return true;
    } catch (const std::exception& e) {
        DEFAULT_LOGE("Failed to create demuxer thread: %s", e.what());
        setState(State::ERROR);
        return false;
    }
}


// 停止解复用器 停止线程 并设置状态为已停止
void Demuxer::stop() {
    if (getState() == State::IDLE || getState() == State::STOPPED) {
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
    if (demuxer_thread_ && demuxer_thread_->joinable()) {
        demuxer_thread_->join();
        demuxer_thread_.reset();
    }
    
    setState(State::STOPPED);
    DEFAULT_LOGI("Demuxer stopped");
}

// 暂停解复用器 设置暂停标志 并设置状态为暂停
void Demuxer::pause() {
    if (getState() == State::RUNNING) {
        should_pause_ = true;
        setState(State::PAUSED);
        DEFAULT_LOGI("Demuxer paused");
    }
}

// 恢复解复用器 设置暂停标志为false 并设置状态为运行中
void Demuxer::resume() {
    if (getState() == State::PAUSED) {
        should_pause_ = false;
        setState(State::RUNNING);
        pause_cv_.notify_all();
        DEFAULT_LOGI("Demuxer resumed");
    }
}

// 获取解复用器状态
Demuxer::State Demuxer::getState() const {
    return state_.load();
}

// 检查解复用器是否正在运行
bool Demuxer::isRunning() const {
    State current_state = getState();
    return current_state == State::RUNNING || current_state == State::PAUSED;
}

// 设置视频包回调函数
void Demuxer::setVideoPacketCallback(VideoPacketCallback callback) {
    // 使用移动语义 避免拷贝
    video_packet_callback_ = std::move(callback);
    DEFAULT_LOGD("Video packet callback set");
}

// 设置音频包回调函数
void Demuxer::setAudioPacketCallback(AudioPacketCallback callback) {
    // 使用移动语义 避免拷贝
    audio_packet_callback_ = std::move(callback);
    DEFAULT_LOGD("Audio packet callback set");
}

// 获取视频流索引
int Demuxer::getVideoStreamIndex() const {
    return video_stream_index_;
}

// 获取音频流索引
int Demuxer::getAudioStreamIndex() const {
    return audio_stream_index_;
}

// 获取视频流编码参数
AVCodecParameters* Demuxer::getVideoCodecParameters() const {
    if (format_context_ == nullptr || video_stream_index_ == -1) {
        return nullptr;
    }
    return format_context_->streams[video_stream_index_]->codecpar;
}

// 获取音频流编码参数
AVCodecParameters* Demuxer::getAudioCodecParameters() const {
    if (format_context_ == nullptr || audio_stream_index_ == -1) {
        return nullptr;
    }
    return format_context_->streams[audio_stream_index_]->codecpar;
}

// 获取媒体文件时长
int64_t Demuxer::getDurationMs() const {
    if (format_context_ == nullptr || format_context_->duration == AV_NOPTS_VALUE) {
        return -1;
    }
    return format_context_->duration / 1000; // 转换为毫秒
}

// 是否包含视频流
bool Demuxer::hasVideoStream() const {
    return video_stream_index_ != -1;
}

// 是否包含音频流
bool Demuxer::hasAudioStream() const {
    return audio_stream_index_ != -1;
}

// 解复用器线程函数 持续读取视频和音频包并通过回调函数分发
void Demuxer::demuxerThreadFunc() {
    DEFAULT_LOGI("Demuxer thread started");
    
    // 分配数据包
    AVPacket* packet = av_packet_alloc();
    if (!packet) {
        DEFAULT_LOGE("Failed to allocate packet");
        setState(State::ERROR);
        return;
    }


    // 不断的读取数据包 直到停止
    while (!should_stop_) {
        // 处理暂停状态
        if (should_pause_) {
            std::unique_lock<std::mutex> lock(state_mutex_);
            // 如果暂停了 则等待 直到恢复或停止
            pause_cv_.wait(lock, [this] { return !should_pause_ || should_stop_; });
            if (should_stop_) {
                // 如果停止了 则退出循环
                break;
            }
        }
        
        // 读取数据包
        int ret = av_read_frame(format_context_, packet);
        if (ret < 0) {
            // 如果读取到文件末尾 则退出循环
            if (ret == AVERROR_EOF) {
                DEFAULT_LOGI("Reached end of file");
            } else {
                // 如果读取到错误 则设置状态为错误
                DEFAULT_LOGE("Error reading frame: %s", get_error_string(ret));
                setState(State::ERROR);
            }
            // break;
            // 不要退出 而是休眠等待 因为seek的时候可能已经读完了 如果退出了解复用 那么解码器和渲染器就无法继续工作了
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        
        // 处理视频包和音频包
        if (packet->stream_index == video_stream_index_) {
            // 如果设置了回调函数，调用回调函数
            if (video_packet_callback_) {
                // 对于player来说 回调函数就是把解复用的包放入线程安全队列中
                video_packet_callback_(packet);
            }
            
            // 打印日志
            DEFAULT_LOGD("Read video packet: pts=%lld, dts=%lld, size=%d",
                 packet->pts, packet->dts, packet->size);
        } else if (packet->stream_index == audio_stream_index_) {
            // 处理音频包
            if (audio_packet_callback_) {
                // 对于player来说 回调函数就是把解复用的包放入线程安全队列中
                audio_packet_callback_(packet);
            }
            
            // 打印日志
            DEFAULT_LOGD("Read audio packet: pts=%lld, dts=%lld, size=%d",
                 packet->pts, packet->dts, packet->size);
        }
        
        av_packet_unref(packet);
        
        // 添加小延时避免过度消耗CPU
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    
    // 释放数据包
    av_packet_free(&packet);
    DEFAULT_LOGI("Demuxer thread finished");
}

// 初始化格式上下文
bool Demuxer::initFormatContext() {
    // 分配格式上下文
    format_context_ = avformat_alloc_context();
    if (!format_context_) {
        DEFAULT_LOGE("Failed to allocate format context");
        return false;
    }
    
    // 打开输入文件 file_path是初始化时传入的文件路径
    int ret = avformat_open_input(&format_context_, file_path_.c_str(), nullptr, nullptr);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to open input file '%s': %s", file_path_.c_str(), get_error_string(ret));
        avformat_free_context(format_context_);
        format_context_ = nullptr;
        return false;
    }
    
    // 查找流信息
    ret = avformat_find_stream_info(format_context_, nullptr);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to find stream info: %s", get_error_string(ret));
        avformat_close_input(&format_context_);
        return false;
    }
    
    // 打印媒体信息（调试用）
    av_dump_format(format_context_, 0, file_path_.c_str(), 0);
    
    return true;
}

bool Demuxer::findVideoStream() {
    video_stream_index_ = -1;
    
    // 遍历所有流 找到视频流
    for (unsigned int i = 0; i < format_context_->nb_streams; i++) {
        if (format_context_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            video_stream_index_ = i;
            break;
        }
    }
    
    if (video_stream_index_ == -1) {
        DEFAULT_LOGW("No video stream found in file");
        return false;
    }
    
    AVStream* video_stream = format_context_->streams[video_stream_index_];
    DEFAULT_LOGI("Found video stream at index %d", video_stream_index_);
    DEFAULT_LOGI("Video codec: %s", avcodec_get_name(video_stream->codecpar->codec_id));
    DEFAULT_LOGI("Video resolution: %dx%d", video_stream->codecpar->width, video_stream->codecpar->height);
    
    return true;
}

bool Demuxer::findAudioStream() {
    audio_stream_index_ = -1;
    
    // 遍历所有流 找到音频流
    for (unsigned int i = 0; i < format_context_->nb_streams; i++) {
        if (format_context_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            audio_stream_index_ = i;
            break;
        }
    }
    
    if (audio_stream_index_ == -1) {
        DEFAULT_LOGW("No audio stream found in file");
        return false;
    }
    
    AVStream* audio_stream = format_context_->streams[audio_stream_index_];
    DEFAULT_LOGI("Found audio stream at index %d", audio_stream_index_);
    DEFAULT_LOGI("Audio codec: %s", avcodec_get_name(audio_stream->codecpar->codec_id));
    DEFAULT_LOGI("Audio channels: %d", audio_stream->codecpar->channels);
    DEFAULT_LOGI("Audio sample rate: %d", audio_stream->codecpar->sample_rate);
    
    return true;
}

void Demuxer::cleanup() {
    if (format_context_) {
        avformat_close_input(&format_context_);
        format_context_ = nullptr;
    }
}

void Demuxer::setState(State new_state) {
    State old_state = state_.exchange(new_state);
    if (old_state != new_state) {
        DEFAULT_LOGD("Demuxer state changed: %d -> %d", static_cast<int>(old_state), static_cast<int>(new_state));
    }
}

// 获取视频流时间基
AVRational Demuxer::getVideoTimeBase() const {
    if (format_context_ == nullptr || video_stream_index_ == -1) {
        return {0, 1};
    }
    return format_context_->streams[video_stream_index_]->time_base;
}

// 获取音频流时间基
AVRational Demuxer::getAudioTimeBase() const {
    if (format_context_ == nullptr || audio_stream_index_ == -1) {
        return {0, 1};
    }
    return format_context_->streams[audio_stream_index_]->time_base;
}

// 获取视频流帧率
AVRational Demuxer::getVideoFrameRate() const {
    if (format_context_ == nullptr || video_stream_index_ == -1) {
        return {0, 1};
    }
    
    AVStream* video_stream = format_context_->streams[video_stream_index_];
    
    // 优先使用 avg_frame_rate，如果不可用则使用 r_frame_rate
    if (video_stream->avg_frame_rate.num > 0 && video_stream->avg_frame_rate.den > 0) {
        return video_stream->avg_frame_rate;
    } else if (video_stream->r_frame_rate.num > 0 && video_stream->r_frame_rate.den > 0) {
        return video_stream->r_frame_rate;
    } else {
        // 如果都不可用，尝试从编解码器上下文推断（常见的25fps）
        DEFAULT_LOGW("No frame rate information available, using default 25fps");
        return {25, 1};
    }
}

// 跳转到指定时间位置
bool Demuxer::seek(int64_t timestamp_ms) {
    DEFAULT_LOGI("Seeking to position: %lld ms", timestamp_ms);
    
    if (!format_context_) {
        DEFAULT_LOGE("Format context is null, cannot seek");
        return false;
    }
    
    // 将毫秒转换为AV_TIME_BASE单位
    int64_t timestamp_av = timestamp_ms * AV_TIME_BASE / 1000;
    
    // 使用av_seek_frame进行跳转
    // AVSEEK_FLAG_BACKWARD: 跳转到关键帧，可能比目标时间稍早
    int ret = av_seek_frame(format_context_, -1, timestamp_av, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) {
        DEFAULT_LOGE("Failed to seek to timestamp %lld: %s", timestamp_ms, get_error_string(ret));
        return false;
    }
    
    DEFAULT_LOGI("Successfully seeked to timestamp: %lld ms", timestamp_ms);
    return true;
}
