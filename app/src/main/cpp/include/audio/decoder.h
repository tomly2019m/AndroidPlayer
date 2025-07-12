//
// Created by 唐良平 on 7/10/2025.
//

#ifndef ANDROIDPLAYER_AUDIO_DECODER_H
#define ANDROIDPLAYER_AUDIO_DECODER_H

#include <thread>
#include <atomic>
#include <memory>
#include <functional>
#include <mutex>
#include <condition_variable>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/avutil.h"
#include "libavutil/frame.h"
#include "libswresample/swresample.h"
#include "libavutil/opt.h"
#include "libavutil/channel_layout.h"
#include "libavutil/samplefmt.h"
}

/**
 * 音频解码器类 - 负责解码音频包为PCM格式帧
 * 运行在独立线程中，从外部队列消费音频包并输出PCM格式的解码帧
 */
class AudioDecoder {
public:
    // 解码器状态枚举
    enum class State {
        IDLE,           // 空闲状态
        PREPARING,      // 准备中（初始化解码器）
        RUNNING,        // 运行中
        PAUSED,         // 暂停
        STOPPED,        // 已停止
        FLUSHING,       // 刷新状态（处理剩余帧）
        ERROR           // 错误状态
    };

    // PCM帧数据结构
    struct PCMFrame {
        uint8_t* data;              // PCM数据缓冲区
        int data_size;              // 数据大小（字节）
        int sample_rate;            // 采样率
        int channels;               // 声道数
        int samples_per_channel;    // 每声道采样数
        AVSampleFormat sample_format; // 采样格式
        int64_t pts;                // 时间戳
        
        PCMFrame() : data(nullptr), data_size(0), sample_rate(0), 
                    channels(0), samples_per_channel(0), 
                    sample_format(AV_SAMPLE_FMT_NONE), pts(0) {}
    };

    // PCM帧回调函数类型（输出给音频渲染器）
    using PCMFrameCallback = std::function<void(const PCMFrame&)>;
    
    // 数据包获取回调函数类型（从外部队列获取packet）
    // 返回值：true表示成功获取到packet，false表示队列为空或需要等待
    using PacketGetCallback = std::function<bool(AVPacket**)>;

public:
    AudioDecoder();
    ~AudioDecoder();

    // 禁止拷贝和赋值
    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    /**
     * 初始化解码器
     * @param codecpar 编解码器参数（从Demuxer获取）
     * @param target_sample_rate 目标采样率（0表示使用原始采样率）
     * @param target_channels 目标声道数（0表示使用原始声道数）
     * @param target_sample_format 目标采样格式（AV_SAMPLE_FMT_NONE表示使用原始格式）
     * @return 是否成功初始化
     */
    bool init(AVCodecParameters* codecpar, 
              int target_sample_rate = 0, 
              int target_channels = 0,
              AVSampleFormat target_sample_format = AV_SAMPLE_FMT_S16);

    /**
     * 启动解码线程
     * @return 是否成功启动
     */
    bool start();

    /**
     * 停止解码线程
     */
    void stop();

    /**
     * 暂停解码
     */
    void pause();

    /**
     * 恢复解码
     */
    void resume();

    /**
     * 刷新解码器（获取缓冲的帧）
     */
    void flush();

    /**
     * 重置解码器状态（用于seek操作）
     */
    void reset();

    /**
     * 设置seek目标时间戳（毫秒）
     * 解码器将丢弃PTS小于目标时间戳的所有帧
     * @param target_pts_ms 目标时间戳（毫秒）
     */
    void setSeekTargetPts(int64_t target_pts_ms);

    /**
     * 设置音频时间基（用于PTS转换）
     * @param time_base 音频时间基
     */
    void setAudioTimeBase(AVRational time_base);

    /**
     * 获取当前状态
     * @return 当前状态
     */
    State getState() const;

    /**
     * 是否正在运行
     * @return 运行状态
     */
    bool isRunning() const;

    /**
     * 设置PCM帧输出回调（输出给音频渲染器）
     * @param callback 回调函数
     */
    void setPCMFrameCallback(PCMFrameCallback callback);

    /**
     * 设置数据包获取回调（从外部队列获取packet）
     * @param callback 回调函数
     */
    void setPacketGetCallback(PacketGetCallback callback);

    /**
     * 获取解码器信息
     */
    std::string getCodecName() const;
    int getSampleRate() const;
    int getChannels() const;
    int getTargetSampleRate() const;
    int getTargetChannels() const;
    AVSampleFormat getSampleFormat() const;
    AVSampleFormat getTargetSampleFormat() const;

    /**
     * 获取统计信息
     */
    int64_t getDecodedFrameCount() const;
    int64_t getDroppedFrameCount() const;

private:
    /**
     * 解码线程主函数
     */
    void decoderThreadFunc();

    /**
     * 初始化解码器上下文
     * @param codecpar 编解码器参数
     * @return 是否成功
     */
    bool initCodecContext(AVCodecParameters* codecpar);

    /**
     * 初始化音频重采样上下文
     * @return 是否成功
     */
    bool initSwrContext();

    /**
     * 分配PCM输出缓冲区
     * @return 是否成功
     */
    bool allocatePCMBuffer();

    /**
     * 解码单个数据包
     * @param packet 输入数据包
     * @return 解码是否成功
     */
    bool decodePacket(AVPacket* packet);

    /**
     * 接收解码后的帧并转换为PCM
     * @return 是否还有更多帧
     */
    bool receiveFrames();

    /**
     * 转换帧格式为目标PCM格式
     * @param src_frame 源帧
     * @return 是否转换成功
     */
    bool convertToPCM(AVFrame* src_frame);

    /**
     * 清理资源
     */
    void cleanup();

    /**
     * 清理重采样相关资源
     */
    void cleanupSwrContext();

    /**
     * 设置状态
     * @param new_state 新状态
     */
    void setState(State new_state);

    /**
     * 从外部队列获取数据包
     * @param packet 输出数据包指针
     * @return 是否成功获取
     */
    bool getPacketFromQueue(AVPacket** packet);

private:
    // FFmpeg相关
    const AVCodec* codec_;                      // 解码器
    AVCodecContext* codec_context_;             // 解码器上下文
    AVFrame* frame_;                           // 解码输出帧
    AVFrame* pcm_frame_;                       // PCM输出帧
    
    // 音频重采样相关
    SwrContext* swr_context_;                  // 音频重采样上下文
    uint8_t* pcm_buffer_;                      // PCM数据缓冲区
    int pcm_buffer_size_;                      // PCM缓冲区大小
    int max_samples_per_channel_;              // 每声道最大采样数
    
    // 目标音频参数
    int target_sample_rate_;                   // 目标采样率
    int target_channels_;                      // 目标声道数
    AVSampleFormat target_sample_format_;      // 目标采样格式
    uint64_t target_channel_layout_;           // 目标声道布局（兼容旧版本FFmpeg）

    // 线程控制
    std::unique_ptr<std::thread> decoder_thread_;   // 解码线程
    std::atomic<State> state_;                      // 当前状态
    std::atomic<bool> should_stop_;                 // 停止标志
    std::atomic<bool> should_pause_;                // 暂停标志
    std::atomic<bool> should_flush_;                // 刷新标志

    // 回调函数
    PCMFrameCallback pcm_frame_callback_;           // PCM帧输出回调
    PacketGetCallback packet_get_callback_;         // 数据包获取回调

    // 线程同步
    mutable std::mutex state_mutex_;
    std::condition_variable pause_cv_;
    
    // 统计信息
    std::atomic<int64_t> decoded_frame_count_;      // 已解码帧数
    std::atomic<int64_t> dropped_frame_count_;      // 丢弃帧数

    // Seek相关
    AVRational audio_time_base_;                    // 音频时间基（用于PTS转换）
    std::atomic<int64_t> seek_target_pts_ms_;       // seek目标时间戳（毫秒）
    std::atomic<bool> has_seek_target_;             // 是否有seek目标
};

#endif //ANDROIDPLAYER_AUDIO_DECODER_H