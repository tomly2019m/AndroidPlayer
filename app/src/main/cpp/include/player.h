//
// Created by 唐良平 on 7/10/2025.
//
#include "demuxer/demuxer.h"
#include "util/queue.h"
#include "util/circular_buffer.h"
#include "video/decoder.h"
#include "video/render.h"
#include "audio/decoder.h"
#include "AAudioRender.h"
#include <string>
#include <jni.h>
#include <fstream>
#include <memory>
#include <atomic>
#include <chrono>

extern "C" {
#include "libavcodec/avcodec.h"
}

class Player {
public:
    // 播放器状态枚举
    enum PlayerState {
        IDLE,       // 空闲状态
        PLAYING,    // 正在播放
        PAUSED,     // 暂停状态
        STOPPED,    // 停止状态
        ERROR       // 错误状态
    };

    // 构造函数和析构函数
    Player();
    ~Player();

    // 数据源和渲染相关
    int setDataSource(const std::string& filePath);     // 设置数据源
    int setSurface(JNIEnv* env, jobject surface);       // 设置渲染表面
    
    // 基本播放控制方法
    int play();     // 开始播放，返回0表示成功，负数表示错误
    int pause();    // 暂停播放，返回0表示成功，负数表示错误
    int stop();     // 停止播放
    
    // 播放位置控制
    int seek(double position);  // 跳转到指定位置(秒)，返回0表示成功，负数表示错误
    
    // 获取当前播放状态
    PlayerState getState() const;
    
    // 获取播放信息
    double getDuration() const;     // 获取总时长
    double getPosition() const;     // 获取当前位置

    // 音频控制
    void setVolume(float volume);   // 设置音量 (0.0-1.0)
    float getVolume() const;        // 获取当前音量
    void setAudioDelayCompensation(double delay_seconds); // 设置音频延迟补偿
    double getAudioDelayCompensation() const;            // 获取音频延迟补偿
    
    // 音频采样率设置和查询
    void setAudioSampleRate(int sample_rate);           // 设置音频采样率
    int getAudioSampleRate() const;                     // 获取当前音频采样率
    int getOriginalAudioSampleRate() const;             // 获取原始音频采样率
    
    // 水印控制
    int setWatermark(const char* watermark_path, float x = 0.8f, float y = 0.8f, float scale = 0.2f, float alpha = 0.8f);  // 设置水印
    int clearWatermark();                               // 清除水印
    bool isWatermarkEnabled() const;                    // 检查水印是否启用
    
    // 播放速度控制
    int setSpeed(float speed);                          // 设置播放速度 (0.25-4.0)
    float getSpeed() const;                             // 获取当前播放速度

private:
    PlayerState currentState;    // 当前播放器状态
    std::string dataSource;     // 数据源路径
    jobject nativeSurface;      // Android Surface对象
    JavaVM* javaVM;            // Java虚拟机指针
    
    double duration;           // 媒体总时长
    double currentPosition;    // 当前播放位置
    float volume_;             // 音量 (0.0-1.0)
    std::atomic<float> playback_speed_;  // 播放速度 (0.25-4.0)
    
    // 音视频同步相关
    std::atomic<double> master_clock_;        // 主时钟（秒）
    std::atomic<double> video_clock_;         // 视频时钟（秒）
    std::atomic<double> audio_clock_;         // 音频时钟（秒）
    AVRational video_time_base_;              // 视频时间基
    AVRational audio_time_base_;              // 音频时间基
    AVRational video_frame_rate_;             // 视频帧率
    std::chrono::steady_clock::time_point start_time_; // 播放开始时间
    bool sync_initialized_;                   // 同步是否已初始化
    double audio_delay_compensation_;         // 音频延迟补偿（秒）
    std::atomic<double> audio_playback_position_;  // 音频播放位置（秒）
    int preferred_audio_sample_rate_;         // 用户设置的首选音频采样率（0表示使用原始采样率）
    int original_audio_sample_rate_;          // 原始音频采样率
    int current_audio_sample_rate_;           // 当前实际使用的音频采样率
    
    // 核心组件 - 视频
    std::unique_ptr<Demuxer> demuxer;                    // 解复用器
    std::unique_ptr<VideoDecoder> videoDecoder;          // 视频解码器
    std::unique_ptr<VideoRender> videoRender;            // 视频渲染器
    std::unique_ptr<ThreadSafeQueue<AVPacket*>> videoPacketQueue;  // 视频数据包队列
    std::unique_ptr<ThreadSafeQueue<VideoDecoder::YUVFrame*>> yuvFrameQueue;  // YUV帧队列
    
    // 核心组件 - 音频
    std::unique_ptr<AudioDecoder> audioDecoder;          // 音频解码器
    std::unique_ptr<AAudioRender> audioRender;           // 音频渲染器
    std::unique_ptr<ThreadSafeQueue<AVPacket*>> audioPacketQueue;  // 音频数据包队列
    std::unique_ptr<CircularBuffer> audioCircularBuffer;  // 音频环形缓冲区，替代PCM帧队列
    
    // 输出文件 (保留但不使用)
    std::ofstream yuvFile;                               // YUV输出文件流
    std::string yuvFilePath;                             // YUV文件路径
    
    // 私有方法
    void setState(PlayerState state);
    int initializePlayer();    // 初始化播放器
    void cleanup();           // 清理资源
    
    // 视频相关回调函数
    void onVideoPacket(AVPacket* packet);               // 视频包回调
    void onYUVFrame(const VideoDecoder::YUVFrame& frame); // YUV帧回调
    void onRenderComplete(int64_t pts);                 // 渲染完成回调
    
    // 音频相关回调函数
    void onAudioPacket(AVPacket* packet);               // 音频包回调
    void onPCMFrame(const AudioDecoder::PCMFrame& frame); // PCM帧回调
    
    // 视频队列操作
    bool getVideoPacketFromQueue(AVPacket** packet);         // 从队列获取视频数据包
    void putVideoPacketToQueue(AVPacket* packet);            // 向队列添加视频数据包
    bool getYUVFrameFromQueue(VideoRender::YUVFrame** frame);  // 从YUV队列获取帧
    void putYUVFrameToQueue(VideoDecoder::YUVFrame* frame);    // 向YUV队列添加帧
    
    // 音频队列操作
    bool getAudioPacketFromQueue(AVPacket** packet);         // 从队列获取音频数据包
    void putAudioPacketToQueue(AVPacket* packet);            // 向队列添加音频数据包
    
    // 音频环形缓冲区操作
    void writePCMDataToBuffer(const AudioDecoder::PCMFrame& frame);  // 将PCM帧数据写入环形缓冲区
    size_t readPCMDataFromBuffer(void* data, size_t size);    // 从环形缓冲区读取PCM数据
    
    // 文件操作 (保留但不使用)
    bool initYUVFile();                                 // 初始化YUV输出文件
    void writeYUVFrame(const VideoDecoder::YUVFrame& frame); // 写入YUV帧到文件
    
    // YUV帧转换和清理
    VideoDecoder::YUVFrame* copyYUVFrame(const VideoDecoder::YUVFrame& srcFrame);  // 复制YUV帧
    void freeYUVFrame(VideoDecoder::YUVFrame* frame);   // 释放YUV帧内存
    VideoRender::YUVFrame* convertToRenderFrame(const VideoDecoder::YUVFrame* decoderFrame); // 转换为渲染帧格式
    
    // PCM帧处理（不再需要复制和释放，直接写入环形缓冲区）
    
    // AAudio回调函数
    static int audioCallback(AAudioStream* stream, void* userData, void* audioData, int32_t numFrames);
    
    // 音视频同步方法
    void initializeSync();                       // 初始化同步
    void resetSync();                           // 重置同步状态
    double ptsToSeconds(int64_t pts, AVRational time_base); // PTS转换为秒
    double getVideoFrameDuration();             // 获取视频帧间隔（秒）
    void updateMasterClock();                   // 更新主时钟
    void updateVideoClock(int64_t pts);         // 更新视频时钟
    void updateAudioClock(int64_t pts);         // 更新音频时钟
    void updateAudioClockFromPlayback(double playback_position); // 基于播放位置更新音频时钟
    double getClockDiff();                      // 获取音视频时间差
    bool shouldDropVideoFrame(int64_t video_pts); // 是否应该丢弃视频帧
    void syncVideoToAudio();                    // 视频同步到音频（音频为主时钟）
    double getVideoFrameTargetTime(int64_t pts); // 获取视频帧的目标显示时间
    bool shouldRenderVideoFrameNow(int64_t pts); // 检查是否应该立即渲染视频帧
};
