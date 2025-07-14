//
// Created by 唐良平 on 7/10/2025.
// 这个文件是所有native函数的入口文件
//
#include "util/queue.h"
#include <jni.h>
#include "log.h"
#include "player.h"

#define TAG "NativeLib"

// 辅助函数：从Java对象获取Player实例
static Player* getPlayerFromJava(JNIEnv* env, jobject thiz) {
    jclass clazz = env->GetObjectClass(thiz);
    jfieldID field = env->GetFieldID(clazz, "nativeContext", "J");
    if (field == nullptr) {
        LOGE(TAG, "Failed to get nativeContext field");
        return nullptr;
    }
    
    jlong ptr = env->GetLongField(thiz, field);
    return reinterpret_cast<Player*>(ptr);
}

// 辅助函数：将Player实例设置到Java对象
static void setPlayerToJava(JNIEnv* env, jobject thiz, Player* player) {
    jclass clazz = env->GetObjectClass(thiz);
    jfieldID field = env->GetFieldID(clazz, "nativeContext", "J");
    if (field == nullptr) {
        LOGE(TAG, "Failed to get nativeContext field");
        return;
    }
    
    env->SetLongField(thiz, field, reinterpret_cast<jlong>(player));
}

// 辅助函数：将jstring转换为C++字符串
static std::string jstringToString(JNIEnv* env, jstring jstr) {
    if (jstr == nullptr) {
        return "";
    }
    
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    std::string result(chars);
    env->ReleaseStringUTFChars(jstr, chars);
    return result;
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativePlay(JNIEnv *env, jobject thiz, jstring file,
                                                 jobject surface) {
    LOGI(TAG, "nativePlay called");
    
    // 1. 获取或创建Player实例
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGI(TAG, "Creating new Player instance");
        player = new Player();
        setPlayerToJava(env, thiz, player);
    }
    
    // 2. 转换文件路径
    std::string filePath = jstringToString(env, file);
    if (filePath.empty()) {
        LOGE(TAG, "File path is empty");
        return -1;
    }
    LOGI(TAG, "Playing file: %s", filePath.c_str());
    
    // 3. 设置数据源
    if (player->setDataSource(filePath) != 0) {
        LOGE(TAG, "Failed to set data source");
        return -2;
    }
    
    // 4. 设置渲染表面（如果提供）
    if (surface != nullptr) {
        if (player->setSurface(env, surface) != 0) {
            LOGE(TAG, "Failed to set surface");
            return -3;
        }
    } else {
        LOGW(TAG, "Surface is null - audio only playback");
    }
    
    // 5. 开始播放
    int result = player->play();
    if (result != 0) {
        LOGE(TAG, "Failed to start playback");
        return -4;
    }
    
    LOGI(TAG, "nativePlay completed successfully");
    return 0;
}

extern "C"
JNIEXPORT void JNICALL
Java_com_example_androidplayer_Player_nativePause(JNIEnv *env, jobject thiz, jboolean p) {
    LOGI(TAG, "nativePause called with param: %s", p ? "true" : "false");
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return;
    }
    
    if (p) {
        // 暂停播放
        player->pause();
    } else {
        // 恢复播放
        player->play();
    }
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeStop(JNIEnv *env, jobject thiz) {
    LOGI(TAG, "nativeStop called");
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }
    // 先停止播放器
    int ret = player->stop();
    
    // 销毁C++对象
    LOGI(TAG, "Deleting Player object in nativeStop");
    delete player;
    
    // 清空Java对象中的指针绑定
    setPlayerToJava(env, thiz, nullptr);
    LOGI(TAG, "Player object destroyed and Java binding cleared");
    
    return ret;
}

extern "C"
JNIEXPORT jdouble JNICALL
Java_com_example_androidplayer_Player_nativeGetDuration(JNIEnv *env, jobject thiz) {
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return 0.0;
    }
    
    return player->getDuration();
}

extern "C"
JNIEXPORT jdouble JNICALL
Java_com_example_androidplayer_Player_nativeGetPosition(JNIEnv *env, jobject thiz) {
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return 0.0;
    }
    
    return player->getPosition();
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeSeek(JNIEnv *env, jobject thiz, jdouble position) {
    LOGI(TAG, "nativeSeek called - position: %.2f%% (%.2f/1.0)", position * 100, position);
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }
    
    int result = player->seek(static_cast<double>(position));
    if (result == 0) {
        LOGI(TAG, "nativeSeek completed successfully");
    } else {
        LOGE(TAG, "nativeSeek failed with error: %d", result);
    }
    
    return result;
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeSetSpeed(JNIEnv *env, jobject thiz, jfloat speed) {
    LOGI(TAG, "nativeSetSpeed called - speed: %.2f", speed);
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }
    
    int result = player->setSpeed(static_cast<float>(speed));
    if (result == 0) {
        LOGI(TAG, "nativeSetSpeed completed successfully");
    } else {
        LOGE(TAG, "nativeSetSpeed failed with error: %d", result);
    }
    
    return result;
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeSetWatermark(JNIEnv *env, jobject thiz, jstring watermark_path,
                                                        jfloat x, jfloat y, jfloat scale, jfloat alpha) {
    LOGI(TAG, "nativeSetWatermark called - path: %s, pos:(%.2f,%.2f), scale:%.2f, alpha:%.2f", 
         watermark_path ? "provided" : "null", x, y, scale, alpha);
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }
    
    // 转换水印路径
    std::string path = jstringToString(env, watermark_path);
    if (path.empty()) {
        LOGE(TAG, "Watermark path is empty");
        return -2;
    }
    
    // 设置水印
    int result = player->setWatermark(path.c_str(), x, y, scale, alpha);
    if (result == 0) {
        LOGI(TAG, "nativeSetWatermark completed successfully");
    } else {
        LOGE(TAG, "nativeSetWatermark failed with error: %d", result);
    }
    
    return result;
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeClearWatermark(JNIEnv *env, jobject thiz) {
    LOGI(TAG, "nativeClearWatermark called");
    
    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }
    
    // 清除水印
    int result = player->clearWatermark();
    if (result == 0) {
        LOGI(TAG, "nativeClearWatermark completed successfully");
    } else {
        LOGE(TAG, "nativeClearWatermark failed with error: %d", result);
    }
    
    return result;
}
extern "C"
JNIEXPORT jint JNICALL
Java_com_example_androidplayer_Player_nativeSeekPreview(JNIEnv *env, jobject thiz,
                                                        jdouble position) {
    LOGI(TAG, "nativeSeekPreview called");

    Player* player = getPlayerFromJava(env, thiz);
    if (player == nullptr) {
        LOGE(TAG, "Player instance is null");
        return -1;
    }

    int result = player->seekPreview(static_cast<double>(position));
    return result;
}

extern "C"
JNIEXPORT jboolean JNICALL
Java_com_example_androidplayer_Previewer_generateThumbnailAt(JNIEnv *env, jobject thiz,
                                                            jstring videoPath, jdouble timeStamp, jstring outputPath) {
    LOGI(TAG, "generateThumbnailAt called with timeStamp: %.2f", timeStamp);
    
    if (videoPath == nullptr || outputPath == nullptr) {
        LOGE(TAG, "Video path or output path is null");
        return JNI_FALSE;
    }
    
    std::string video = jstringToString(env, videoPath);
    std::string output = jstringToString(env, outputPath);
    LOGI(TAG, "Video path: %s, Output path: %s", video.c_str(), output.c_str());
    
    // 创建一个临时的Player实例来生成缩略图
    Player* thumbnailPlayer = new Player();
    if (thumbnailPlayer == nullptr) {
        LOGE(TAG, "Failed to create thumbnail player");
        return JNI_FALSE;
    }
    
    // 设置数据源
    if (thumbnailPlayer->setDataSource(video) != 0) {
        LOGE(TAG, "Failed to set data source for thumbnail generation");
        delete thumbnailPlayer;
        return JNI_FALSE;
    }
    
    // 生成缩略图
    bool result = thumbnailPlayer->generateThumbnail(timeStamp, output);
    
    // 清理资源
    delete thumbnailPlayer;
    
    LOGI(TAG, "generateThumbnailAt result: %s", result ? "true" : "false");
    return result ? JNI_TRUE : JNI_FALSE;
}