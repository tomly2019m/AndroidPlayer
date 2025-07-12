//
// Created by 唐良平 on 7/10/2025.
//

#ifndef ANDROIDPLAYER_DEMUXER_H
#define ANDROIDPLAYER_DEMUXER_H

#include <thread>
#include <atomic>
#include <string>
#include <memory>
#include <functional>
#include <mutex>
#include <condition_variable>

extern "C" {
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
#include "libavutil/avutil.h"
}

/**
 * 解复用器类 - 负责从媒体文件中解复用视频和音频包
 * 运行在独立线程中，持续读取视频和音频包并通过回调函数分发
 */
class Demuxer {
public:
    // 解复用器状态枚举
    enum class State {
        IDLE,           // 空闲状态
        PREPARING,      // 准备中
        RUNNING,        // 运行中
        PAUSED,         // 暂停
        STOPPED,        // 已停止
        ERROR           // 错误状态
    };

    // 视频包回调函数类型（暂时预留，后续连接队列缓冲器）
    using VideoPacketCallback = std::function<void(AVPacket*)>;
    
    // 音频包回调函数类型（暂时预留，后续连接队列缓冲器）
    using AudioPacketCallback = std::function<void(AVPacket*)>;

public:
    Demuxer();
    ~Demuxer();

    // 禁止拷贝和赋值
    Demuxer(const Demuxer&) = delete;
    Demuxer& operator=(const Demuxer&) = delete;

    /**
     * 打开媒体文件
     * @param file_path 文件路径
     * @return 是否成功打开
     */
    bool openFile(const std::string& file_path);

    /**
     * 关闭媒体文件
     */
    void closeFile();

    /**
     * 启动解复用线程
     * @return 是否成功启动
     */
    bool start();

    /**
     * 停止解复用线程
     */
    void stop();

    /**
     * 暂停解复用
     */
    void pause();

    /**
     * 恢复解复用
     */
    void resume();

    /**
     * 跳转到指定时间位置
     * @param timestamp_ms 目标时间位置(毫秒)
     * @return 是否成功跳转
     */
    bool seek(int64_t timestamp_ms);

    /**
     * 精确跳转到指定时间位置
     * 先跳转到目标时间前的关键帧，然后通过解码器丢弃不需要的帧来实现精确定位
     * @param timestamp_ms 目标时间位置(毫秒)
     * @return 是否成功跳转，返回实际跳转到的关键帧时间戳(毫秒)，-1表示失败
     */
    int64_t accurateSeek(int64_t timestamp_ms);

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
     * 设置视频包回调函数（预留接口）
     * @param callback 回调函数
     */
    void setVideoPacketCallback(VideoPacketCallback callback);

    /**
     * 设置音频包回调函数（预留接口）
     * @param callback 回调函数
     */
    void setAudioPacketCallback(AudioPacketCallback callback);

    /**
     * 获取视频流信息
     * @return 视频流索引，-1表示没有视频流
     */
    int getVideoStreamIndex() const;

    /**
     * 获取音频流信息
     * @return 音频流索引，-1表示没有音频流
     */
    int getAudioStreamIndex() const;

    /**
     * 获取视频编解码器参数
     * @return 编解码器参数，nullptr表示无效
     */
    AVCodecParameters* getVideoCodecParameters() const;

    /**
     * 获取音频编解码器参数
     * @return 编解码器参数，nullptr表示无效
     */
    AVCodecParameters* getAudioCodecParameters() const;

    /**
     * 获取文件总时长（毫秒）
     * @return 时长，-1表示未知
     */
    int64_t getDurationMs() const;

    /**
     * 是否包含视频流
     * @return 是否有视频流
     */
    bool hasVideoStream() const;

    /**
     * 是否包含音频流
     * @return 是否有音频流
     */
    bool hasAudioStream() const;

    /**
     * 获取视频流时间基
     * @return 时间基，如果没有视频流则返回{0, 1}
     */
    AVRational getVideoTimeBase() const;

    /**
     * 获取音频流时间基
     * @return 时间基，如果没有音频流则返回{0, 1}
     */
    AVRational getAudioTimeBase() const;

    /**
     * 获取视频流帧率
     * @return 帧率，如果没有视频流则返回{0, 1}
     */
    AVRational getVideoFrameRate() const;

private:
    /**
     * 解复用线程主函数
     */
    void demuxerThreadFunc();

    /**
     * 初始化FFmpeg格式上下文
     * @return 是否成功
     */
    bool initFormatContext();

    /**
     * 查找视频流
     * @return 是否找到视频流
     */
    bool findVideoStream();

    /**
     * 查找音频流
     * @return 是否找到音频流
     */
    bool findAudioStream();

    /**
     * 清理资源
     */
    void cleanup();

    /**
     * 设置状态
     * @param new_state 新状态
     */
    void setState(State new_state);

private:
    // FFmpeg相关
    AVFormatContext* format_context_;           // 格式上下文
    int video_stream_index_;                    // 视频流索引
    int audio_stream_index_;                    // 音频流索引
    std::string file_path_;                     // 文件路径

    // 线程控制
    std::unique_ptr<std::thread> demuxer_thread_;   // 解复用线程
    std::atomic<State> state_;                      // 当前状态
    std::atomic<bool> should_stop_;                 // 停止标志
    std::atomic<bool> should_pause_;                // 暂停标志

    // 回调函数（预留接口）
    VideoPacketCallback video_packet_callback_;
    AudioPacketCallback audio_packet_callback_;

    // 线程同步
    mutable std::mutex state_mutex_;
    std::condition_variable pause_cv_;
};

#endif //ANDROIDPLAYER_DEMUXER_H
