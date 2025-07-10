//
// Created by 唐良平 on 7/10/2025.
//

#include "player.h"
#include "log.h"

#define TAG "Native Player"

// 构造函数
Player::Player() : currentState(IDLE), demuxer(nullptr), nativeSurface(nullptr), 
                   javaVM(nullptr), duration(0.0), currentPosition(0.0) {
    LOGI(TAG, "Player created");
}

// 析构函数
Player::~Player() {
    cleanup();
    LOGI(TAG, "Player destroyed");
}

// 设置数据源
int Player::setDataSource(const std::string& filePath) {
    LOGI(TAG, "setDataSource: %s", filePath.c_str());
    
    if (currentState != IDLE) {
        LOGW(TAG, "Cannot set data source, player not in IDLE state");
        return -1;
    }
    
    dataSource = filePath;
    LOGI(TAG, "Data source set successfully");
    return 0;
}

// 设置渲染表面
int Player::setSurface(JNIEnv* env, jobject surface) {
    LOGI(TAG, "setSurface called");
    
    if (surface == nullptr) {
        LOGW(TAG, "Surface is null");
        return -1;
    }
    
    // 获取JavaVM指针
    if (env->GetJavaVM(&javaVM) != JNI_OK) {
        LOGE(TAG, "Failed to get JavaVM");
        return -1;
    }
    
    // 创建全局引用
    nativeSurface = env->NewGlobalRef(surface);
    if (nativeSurface == nullptr) {
        LOGE(TAG, "Failed to create global reference for surface");
        return -1;
    }
    
    LOGI(TAG, "Surface set successfully");
    return 0;
}

// 初始化播放器
int Player::initializePlayer() {
    LOGI(TAG, "Initializing player");
    
    if (dataSource.empty()) {
        LOGE(TAG, "Data source not set");
        return -1;
    }
    
    // TODO: 这里需要实现具体的初始化逻辑
    // 1. 创建并初始化 Demuxer
    // 2. 获取媒体信息（时长、编码格式等）
    // 3. 初始化解码器
    // 4. 初始化音频和视频渲染器
    
    // 暂时设置一个默认时长用于测试
    duration = 0.0;
    currentPosition = 0.0;
    
    LOGI(TAG, "Player initialized successfully");
    return 0;
}

// 开始播放
int Player::play() {
    LOGI(TAG, "Player::play() called");
    
    if (currentState == PLAYING) {
        LOGW(TAG, "Player is already playing");
        return 0;
    }
    
    if (currentState == PAUSED) {
        // 从暂停状态恢复播放
        setState(PLAYING);
        LOGI(TAG, "Resume playing from paused state");
        return 0;
    }
    
    // 从IDLE状态开始播放，需要先初始化
    if (currentState == IDLE) {
        if (initializePlayer() != 0) {
            LOGE(TAG, "Failed to initialize player");
            setState(ERROR);
            return -1;
        }
    }
    
    // 从其他状态开始播放
    setState(PLAYING);
    LOGI(TAG, "Start playing");
    
    // TODO: 这里需要实现实际的播放逻辑
    // - 启动解复用线程
    // - 启动音频和视频解码线程
    // - 启动音频和视频渲染线程
    
    return 0;
}

// 暂停播放
int Player::pause() {
    LOGI(TAG, "Player::pause() called");
    
    if (currentState != PLAYING) {
        LOGW(TAG, "Player is not playing, cannot pause");
        return -1;
    }
    
    setState(PAUSED);
    LOGI(TAG, "Player paused");
    
    // TODO: 这里需要实现实际的暂停逻辑
    // - 暂停音频和视频渲染
    // - 保存当前播放位置
    
    return 0;
}

// 停止播放
int Player::stop() {
    LOGI(TAG, "Player::stop() called");
    
    if (currentState == IDLE || currentState == STOPPED) {
        LOGW(TAG, "Player already stopped");
        return 0;
    }
    
    setState(STOPPED);
    currentPosition = 0.0;
    
    // TODO: 这里需要实现实际的停止逻辑
    // - 停止所有线程
    // - 清理解码器
    // - 重置播放位置
    
    LOGI(TAG, "Player stopped");
    return 0;
}

// 获取当前状态
Player::PlayerState Player::getState() const {
    return currentState;
}

// 获取总时长
double Player::getDuration() const {
    return duration;
}

// 获取当前位置
double Player::getPosition() const {
    return currentPosition;
}

// 清理资源
void Player::cleanup() {
    if (demuxer != nullptr) {
        delete demuxer;
        demuxer = nullptr;
    }
    
    // 清理Surface的全局引用
    if (nativeSurface != nullptr && javaVM != nullptr) {
        JNIEnv* env;
        if (javaVM->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) {
            env->DeleteGlobalRef(nativeSurface);
        }
        nativeSurface = nullptr;
    }
}

// 设置播放器状态（私有方法）
void Player::setState(PlayerState state) {
    currentState = state;
    LOGI(TAG, "Player state changed to: %d", state);
}



