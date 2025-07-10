# note：本人使用的是android studio的虚拟安卓 架构是x86_64 无法直接在真机上运行



### day1

#### 交叉编译libffmpeg-tlp.so文件

思路是先将所有的库编译成.a静态库 然后链接成so动态库  编译脚本在根目录下的`script`中，名字为`buildx86_64.sh`。

#### 编译结果

```sh
INSTALL libavutil/stereo3d.h
INSTALL libavutil/threadmessage.h
INSTALL libavutil/time.h
INSTALL libavutil/timecode.h
INSTALL libavutil/timestamp.h
INSTALL libavutil/tree.h
INSTALL libavutil/twofish.h
INSTALL libavutil/version.h
INSTALL libavutil/video_enc_params.h
INSTALL libavutil/xtea.h
INSTALL libavutil/tea.h
INSTALL libavutil/tx.h
INSTALL libavutil/film_grain_params.h
INSTALL libavutil/lzo.h
INSTALL libavutil/avconfig.h
INSTALL libavutil/ffversion.h
INSTALL libavutil/libavutil.pc
开始合并所有so文件为libffmpeg-tlp.so...
正在合并所有so文件...
```

#### 直接运行发现报错，没有log.h文件

![image-20250710093514048](Readme.assets/image-20250710093514048.png)

代码中关于log的部分都标红了，因此log.h中应该只是一个关于安卓日志方法的宏定义，增加`log.h`

```cpp
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
```

再次编译执行，已经正常，无报错

