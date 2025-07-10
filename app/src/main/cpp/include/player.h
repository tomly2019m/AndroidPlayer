//
// Created by 唐良平 on 7/10/2025.
//
#include "demuxer/demuxer.h"
#include "util/queue.h"
#include <string>
#include <jni.h>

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
    
    // 获取当前播放状态
    PlayerState getState() const;
    
    // 获取播放信息
    double getDuration() const;     // 获取总时长
    double getPosition() const;     // 获取当前位置

private:
    PlayerState currentState;    // 当前播放器状态
    Demuxer* demuxer;           // 解复用器指针
    std::string dataSource;     // 数据源路径
    jobject nativeSurface;      // Android Surface对象
    JavaVM* javaVM;            // Java虚拟机指针
    
    double duration;           // 媒体总时长
    double currentPosition;    // 当前播放位置
    
    // 私有方法
    void setState(PlayerState state);
    int initializePlayer();    // 初始化播放器
    void cleanup();           // 清理资源
};
