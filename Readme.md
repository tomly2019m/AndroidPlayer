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
