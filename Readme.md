# note：本人使用的是android studio的虚拟安卓 架构是x86_64 无法直接在真机上运行



### day1

#### 交叉编译libffmpeg-tlp.so文件

思路是先将所有的库编译成.a静态库 然后链接成so动态库  编译脚本在根目录下的`script`中，名字为`buildx86_64.sh`。

#### 编译报错

```sh
with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: error: ../ffmpeg-android/x86_64/lib/libavcodec.a(vp9lpf_16bpp.o): requires dynamic R_X86_64_PC32 reloc against 'ff_pw_m1' which may overflow at runtime; recompile with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: error: ../ffmpeg-android/x86_64/lib/libavcodec.a(vp9mc.o): requires dynamic R_X86_64_PC32 reloc against 'ff_pw_64' which may overflow at runtime; recompile with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: error: ../ffmpeg-android/x86_64/lib/libavcodec.a(vp9mc_16bpp.o): requires dynamic R_X86_64_PC32 reloc against 'ff_pw_1023' which may overflow at runtime; recompile with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: error: ../ffmpeg-android/x86_64/lib/libswscale.a(rgb2rgb.o): requires dynamic R_X86_64_PC32 reloc against 'ff_w1111' which may overflow at runtime; recompile with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: error: ../ffmpeg-android/x86_64/lib/libswscale.a(swscale.o): requires dynamic R_X86_64_PC32 reloc against 'ff_M24A' which may overflow at runtime; recompile with -fPIC
/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147/toolchains/llvm/prebuilt/linux-x86_64/bin/../lib/gcc/x86_64-linux-android/4.9.x/../../../../x86_64-linux-android/bin/ld: warning: shared library text segment is not shareable
clang: error: linker command failed with exit code 1 (use -v to see invocation)
```

查找到的原因：不明，猜测和虚拟机的CPU模拟的指令集有关系 

**解决方案：**禁用相关的指令集优化 在config中添加配置

```sh
--disable-asm \
--disable-mmx \
--disable-mmxext \
--disable-sse \
--disable-sse2 \
--disable-sse3 \
--disable-ssse3 \
--disable-sse4 \
--disable-sse42 \
--disable-avx \
--disable-avx2 \
--disable-inline-asm
```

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
```

#### 直接Android 项目运行发现报错，没有log.h文件

![image-20250710093514048](Readme.assets/image-20250710093514048.png)

代码中关于log的部分都标红了，因此log.h中应该只是一个关于安卓日志方法的宏定义，增加`log.h`

```cpp
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
```

再次编译执行，已经正常，无报错

![image-20250710101624965](Readme.assets/image-20250710101624965.png)

#### 设计项目结构

本项目是一个基于FFmpeg的Android视频播放器，采用分层架构设计，主要包含以下几个核心部分：

##### 项目总体架构

```
AndroidPlayer (Android App)
    ├── Java层 (应用逻辑层)
    │   ├── MainActivity.java    # 主界面活动，负责UI交互
    │   └── Player.java         # 播放器封装类，提供播放控制接口
    │
    ├── JNI层 (桥接层)
    │   ├── native_lib.cpp      # JNI方法实现入口
    │   ├── AAudioRender.cpp/h  # 音频渲染模块
    │   └── ANWRender.cpp/h     # 视频渲染模块 (Android Native Window)
    │
    ├── Native层 (核心处理层)
    │   ├── audio/              # 音频处理模块
    │   ├── video/              # 视频处理模块  
    │   ├── demuxer/            # 解封装模块
    │   └── util/               # 工具类模块
    │
    └── FFmpeg库
        └── libffmpeg-tlp.so    # 编译后的FFmpeg动态库
```

##### JNI层详细目录结构

```
app/src/main/cpp/
├── CMakeLists.txt              # CMake构建配置文件
├── native_lib.cpp              # JNI方法入口文件
├── AAudioRender.cpp            # 音频渲染实现
├── ANWRender.cpp               # 视频渲染实现
├── include/                    # 头文件目录
│   ├── AAudioRender.h          # 音频渲染类头文件
│   ├── ANWRender.h             # 视频渲染类头文件
│   ├── log.h                   # Android日志宏定义
│   └── libavcodec/             # FFmpeg libavcodec 头文件
│   └── libavdevice/            # FFmpeg libavdevice 头文件
│   └── libavfilter/            # FFmpeg libavfilter 头文件
│   └── libavformat/            # FFmpeg libavformat 头文件
│   └── libavutil/              # FFmpeg libavutil 头文件
│   └── libswresample/          # FFmpeg libswresample 头文件
│   └── libswscale/             # FFmpeg libswscale 头文件
└── src/                        # 预留的功能模块目录（当前为空）
    ├── audio/                  # 音频处理模块（预留）
    ├── video/                  # 视频处理模块（预留）
    ├── demuxer/                # 解封装模块（预留）
    └── util/                   # 工具模块（预留）
```

#### 上传视频文件到虚拟安卓机 并检查文件是否可用

![image-20250710104731372](Readme.assets/image-20250710104731372.png)

运行结果显示 文件可用 因此在文件读取时 不会有问题

#### 线程安全队列的实现

实现思路：使用一个固定大小的数组作为缓冲区，定义`head`永远指向队列的头部 和 `tail`指向尾部 每次增加一个元素 `tail+1` 每次出队 `head+1` 使用模运算确保`tail`和`head`不会越界。

#### 队列测试

在play中增加了test的native方法，然后在native中调用刚刚实现的队列 发现无法编译，具体的报错是

![image-20250710131025392](Readme.assets/image-20250710131025392.png)

**解决方案1：**

在queue模板的定义中增加显示的模板实例化

```cpp
// 显式模板实例化 - 这一行非常重要！
template class ThreadSafeQueue<int>;
```

为什么需要显示的模板实例化？

因为i，编译器只能在同一个编译单元中同时看到模板声明和实现时，才能生成具体类型的代码。在我的实现中，我在include中定义了模板头文件，但是实现却放在了另外一个文件中，对于queue的模板定义和实现是分离的，因此需要在`queue.cpp`中显示指定模板实例化。

**更好的解决方案**

把`queue.cpp`实现放在`queue.h`中这样就不用再`queue.cpp`中显示指定模板实例化了。 这和STL的设计方法是一致的，STL也是把模板和实现放在了一起。
