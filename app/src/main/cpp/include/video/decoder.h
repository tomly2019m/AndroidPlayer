//
// Created by 唐良平 on 7/10/2025.
//

#ifndef ANDROIDPLAYER_DECODER_H
#define ANDROIDPLAYER_DECODER_H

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
}

/**
 * 视频解码器类 - 负责解码视频包为视频帧
 * 运行在独立线程中，从外部队列消费视频包并输出解码后的帧
 */
class VideoDecoder {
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

    // 视频帧回调函数类型（输出给渲染器）
    using VideoFrameCallback = std::function<void(AVFrame*)>;
    
    // 数据包获取回调函数类型（从外部队列获取packet）
    // 返回值：true表示成功获取到packet，false表示队列为空或需要等待
    using PacketGetCallback = std::function<bool(AVPacket**)>;

public:
    VideoDecoder();
    ~VideoDecoder();

    // 禁止拷贝和赋值
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    /**
     * 初始化解码器
     * @param codecpar 编解码器参数（从Demuxer获取）
     * @return 是否成功初始化
     */
    bool init(AVCodecParameters* codecpar);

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
     * 设置视频帧输出回调（输出给渲染器）
     * @param callback 回调函数
     */
    void setVideoFrameCallback(VideoFrameCallback callback);

    /**
     * 设置数据包获取回调（从外部队列获取packet）
     * @param callback 回调函数
     */
    void setPacketGetCallback(PacketGetCallback callback);

    /**
     * 获取解码器信息
     */
    std::string getCodecName() const;
    int getWidth() const;
    int getHeight() const;
    AVPixelFormat getPixelFormat() const;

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
     * 解码单个数据包
     * @param packet 输入数据包
     * @return 解码是否成功
     */
    bool decodePacket(AVPacket* packet);

    /**
     * 接收解码后的帧
     * @return 是否还有更多帧
     */
    bool receiveFrames();

    /**
     * 清理资源
     */
    void cleanup();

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

    // 线程控制
    std::unique_ptr<std::thread> decoder_thread_;   // 解码线程
    std::atomic<State> state_;                      // 当前状态
    std::atomic<bool> should_stop_;                 // 停止标志
    std::atomic<bool> should_pause_;                // 暂停标志
    std::atomic<bool> should_flush_;                // 刷新标志

    // 回调函数
    VideoFrameCallback video_frame_callback_;       // 帧输出回调
    PacketGetCallback packet_get_callback_;         // 数据包获取回调

    // 线程同步
    mutable std::mutex state_mutex_;
    std::condition_variable pause_cv_;
    
    // 统计信息
    std::atomic<int64_t> decoded_frame_count_;      // 已解码帧数
    std::atomic<int64_t> dropped_frame_count_;      // 丢弃帧数
};

#endif //ANDROIDPLAYER_DECODER_H
