//
// Created by 唐良平 on 7/10/2025.
// 这个文件是所有native函数的入口文件
//

#include "util/queue.h"
#include <jni.h>
#include "log.h"


extern "C"
JNIEXPORT void JNICALL
Java_com_example_androidplayer_Player_test(JNIEnv *env, jobject thiz) {

    ThreadSafeQueue<int> q(100);
    q.enqueue(100);
    q.enqueue(200);
    LOGI("test queue", "dequeue: %d", q.dequeue());
    LOGI("test queue", "dequeue: %d", q.dequeue());
    // TODO: implement test()
}