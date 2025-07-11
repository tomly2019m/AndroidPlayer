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
#include "libswscale/swscale.h"
#include "libavutil/imgutils.h"
}

/**
 * 视频解码器类 - 负责解码视频包为YUV格式帧
 * 运行在独立线程中，从外部队列消费视频包并输出YUV格式的解码帧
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

    // YUV帧数据结构
    struct YUVFrame {
        uint8_t* y_data;        // Y分量数据
        uint8_t* u_data;        // U分量数据
        uint8_t* v_data;        // V分量数据
        int y_linesize;         // Y分量行大小
        int u_linesize;         // U分量行大小
        int v_linesize;         // V分量行大小
        int width;              // 视频宽度
        int height;             // 视频高度
        int64_t pts;            // 时间戳
        
        YUVFrame() : y_data(nullptr), u_data(nullptr), v_data(nullptr),
                    y_linesize(0), u_linesize(0), v_linesize(0),
                    width(0), height(0), pts(0) {}
    };

    // YUV帧回调函数类型（输出给渲染器）
    using YUVFrameCallback = std::function<void(const YUVFrame&)>;
    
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
     * @param target_width 目标宽度（0表示使用原始宽度）
     * @param target_height 目标高度（0表示使用原始高度）
     * @return 是否成功初始化
     */
    bool init(AVCodecParameters* codecpar, int target_width = 0, int target_height = 0);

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
     * 设置目标时间戳（用于精确seek）
     * 解码器将丢弃PTS小于此时间戳的所有帧
     * @param target_pts_ms 目标时间戳(毫秒)
     */
    void setSeekTargetPts(int64_t target_pts_ms);

    /**
     * 设置视频流时间基（用于精确seek）
     * @param time_base 视频流的时间基
     */
    void setVideoTimeBase(AVRational time_base);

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
     * 设置YUV帧输出回调（输出给渲染器）
     * @param callback 回调函数
     */
    void setYUVFrameCallback(YUVFrameCallback callback);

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
    int getTargetWidth() const;
    int getTargetHeight() const;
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
     * 初始化图像转换上下文
     * @return 是否成功
     */
    bool initSwsContext();

    /**
     * 分配YUV输出缓冲区
     * @return 是否成功
     */
    bool allocateYUVBuffer();

    /**
     * 解码单个数据包
     * @param packet 输入数据包
     * @return 解码是否成功
     */
    bool decodePacket(AVPacket* packet);

    /**
     * 接收解码后的帧并转换为YUV
     * @return 是否还有更多帧
     */
    bool receiveFrames();

    /**
     * 转换帧格式为YUV420P
     * @param src_frame 源帧
     * @return 是否转换成功
     */
    bool convertToYUV(AVFrame* src_frame);

    /**
     * 清理资源
     */
    void cleanup();

    /**
     * 清理转换相关资源
     */
    void cleanupSwsContext();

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
    AVFrame* yuv_frame_;                       // YUV输出帧
    
    // 图像转换相关
    SwsContext* sws_context_;                  // 图像转换上下文
    uint8_t* yuv_buffer_;                      // YUV数据缓冲区
    int yuv_buffer_size_;                      // YUV缓冲区大小
    
    // 目标尺寸
    int target_width_;                         // 目标宽度
    int target_height_;                        // 目标高度

    // 线程控制
    std::unique_ptr<std::thread> decoder_thread_;   // 解码线程
    std::atomic<State> state_;                      // 当前状态
    std::atomic<bool> should_stop_;                 // 停止标志
    std::atomic<bool> should_pause_;                // 暂停标志
    std::atomic<bool> should_flush_;                // 刷新标志

    // 回调函数
    YUVFrameCallback yuv_frame_callback_;           // YUV帧输出回调
    PacketGetCallback packet_get_callback_;         // 数据包获取回调

    // 线程同步
    mutable std::mutex state_mutex_;
    std::condition_variable pause_cv_;
    
    // 统计信息
    std::atomic<int64_t> decoded_frame_count_;      // 已解码帧数
    std::atomic<int64_t> dropped_frame_count_;      // 丢弃帧数

    // 精确seek相关
    std::atomic<bool> is_seeking_;                  // 是否正在进行精确seek
    std::atomic<int64_t> seek_target_pts_ms_;       // 目标时间戳(毫秒)
    AVRational time_base_;                          // 当前视频流的时间基
};

#endif //ANDROIDPLAYER_DECODER_H
