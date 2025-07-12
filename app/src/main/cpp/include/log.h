//
// Created by 唐良平 on 7/10/2025.
//

#ifndef ANDROIDPLAYER_LOG_H
#define ANDROIDPLAYER_LOG_H

#include <android/log.h>
// 定义日志标签和宏
#define LOGD(LOG_TAG, ...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGI(LOG_TAG, ...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(LOG_TAG, ...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(LOG_TAG, ...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGV(LOG_TAG, ...) __android_log_print(ANDROID_LOG_VERBOSE, LOG_TAG, __VA_ARGS__)

#define DEFAULT_TAG "AndroidPlayer"
#define DEFAULT_LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, DEFAULT_TAG, __VA_ARGS__)
#define DEFAULT_LOGI(...) __android_log_print(ANDROID_LOG_INFO, DEFAULT_TAG, __VA_ARGS__)
#define DEFAULT_LOGW(...) __android_log_print(ANDROID_LOG_WARN, DEFAULT_TAG, __VA_ARGS__)
#define DEFAULT_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, DEFAULT_TAG, __VA_ARGS__)
#define DEFAULT_LOGV(...) __android_log_print(ANDROID_LOG_VERBOSE, DEFAULT_TAG, __VA_ARGS__)


#endif //ANDROIDPLAYER_LOG_H
