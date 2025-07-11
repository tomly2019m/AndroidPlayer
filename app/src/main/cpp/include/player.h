//
// Created by 唐良平 on 7/10/2025.
//
#include "demuxer/demuxer.h"
#include "util/queue.h"
#include "video/decoder.h"
#include "video/render.h"
#include <string>
#include <jni.h>
#include <fstream>
#include <memory>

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

private:
    PlayerState currentState;    // 当前播放器状态
    std::string dataSource;     // 数据源路径
    jobject nativeSurface;      // Android Surface对象
    JavaVM* javaVM;            // Java虚拟机指针
    
    double duration;           // 媒体总时长
    double currentPosition;    // 当前播放位置
    
    // 核心组件
    std::unique_ptr<Demuxer> demuxer;                    // 解复用器
    std::unique_ptr<VideoDecoder> videoDecoder;          // 视频解码器
    std::unique_ptr<VideoRender> videoRender;            // 视频渲染器
    std::unique_ptr<ThreadSafeQueue<AVPacket*>> packetQueue;  // 数据包队列
    std::unique_ptr<ThreadSafeQueue<VideoDecoder::YUVFrame*>> yuvFrameQueue;  // YUV帧队列
    
    // 输出文件 (保留但不使用)
    std::ofstream yuvFile;                               // YUV输出文件流
    std::string yuvFilePath;                             // YUV文件路径
    
    // 私有方法
    void setState(PlayerState state);
    int initializePlayer();    // 初始化播放器
    void cleanup();           // 清理资源
    
    // 回调函数
    void onVideoPacket(AVPacket* packet);               // 视频包回调
    void onYUVFrame(const VideoDecoder::YUVFrame& frame); // YUV帧回调
    void onRenderComplete(int64_t pts);                 // 渲染完成回调
    
    // 队列操作
    bool getPacketFromQueue(AVPacket** packet);         // 从队列获取数据包
    void putPacketToQueue(AVPacket* packet);            // 向队列添加数据包
    bool getYUVFrameFromQueue(VideoRender::YUVFrame** frame);  // 从YUV队列获取帧
    void putYUVFrameToQueue(VideoDecoder::YUVFrame* frame);    // 向YUV队列添加帧
    
    // 文件操作 (保留但不使用)
    bool initYUVFile();                                 // 初始化YUV输出文件
    void writeYUVFrame(const VideoDecoder::YUVFrame& frame); // 写入YUV帧到文件
    
    // YUV帧转换和清理
    VideoDecoder::YUVFrame* copyYUVFrame(const VideoDecoder::YUVFrame& srcFrame);  // 复制YUV帧
    void freeYUVFrame(VideoDecoder::YUVFrame* frame);   // 释放YUV帧内存
    VideoRender::YUVFrame* convertToRenderFrame(const VideoDecoder::YUVFrame* decoderFrame); // 转换为渲染帧格式
    void freeRenderFrame(VideoRender::YUVFrame* frame); // 释放渲染帧内存
};
