#!/bin/bash
# FFmpeg Android 构建脚本
# 用于编译生成可被Android调用的so动态库文件 (x86_64架构)
# 将所有库合并为单个libffmpeg-tlp.so文件

# 清理之前的构建文件
make clean

# 设置脚本在遇到错误时立即退出
set -e

# =================================
# Android 构建参数配置
# =================================
# 目标架构设置（64位x86）
ARCH=x86_64
CPU=x86_64
API=21  # Android API级别，21对应Android 5.0
PLATFORM=x86_64
ANDROID=android

# =================================
# NDK 工具链路径配置
# =================================
# Android NDK 根目录路径
export NDK=/home/ubuntu2204/Android/Sdk/ndk/21.3.6528147

# 工具链二进制文件路径
export TOOLCHAIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin

# 系统根目录路径
export SYSROOT=$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot

# 交叉编译工具前缀
export CROSS_PREFIX=$TOOLCHAIN/$ARCH-linux-$ANDROID-

# C/C++ 编译器路径
export CC=$TOOLCHAIN/$PLATFORM-linux-$ANDROID$API-clang
export CXX=$TOOLCHAIN/$PLATFORM-linux-$ANDROID$API-clang++

# 编译输出目录
export PREFIX=../ffmpeg-android/$CPU

# =================================
# FFmpeg 构建函数
# =================================
function build_android {
    echo "开始配置FFmpeg编译选项..."
    ./configure \
    --prefix=$PREFIX \
    --cross-prefix=$CROSS_PREFIX \
    --target-os=android \
    --arch=$ARCH \
    --cpu=$CPU \
    --cc=$CC \
    --cxx=$CXX \
    --nm=$TOOLCHAIN/$ARCH-linux-$ANDROID-nm \
    --strip=$TOOLCHAIN/$ARCH-linux-$ANDROID-strip \
    --enable-cross-compile \
    --sysroot=$SYSROOT \
    --extra-ldexeflags=-pie \
    --enable-runtime-cpudetect \
    --disable-static \
    --enable-shared \
    --disable-ffprobe \
    --disable-ffplay \
    --disable-ffmpeg \
    --disable-debug \
    --disable-doc \
    --enable-avfilter \
    --enable-decoders \
    --disable-protocols \
    --enable-protocol=file \
    --disable-muxers \
    --disable-demuxers \
    --enable-demuxer=mov,mp4,m4a,3gp,3g2,mj2 \
    --enable-demuxer=flv \
    --enable-demuxer=avi \
    --enable-demuxer=matroska,webm \
    --disable-filters \
    --enable-filter=scale \
    --enable-filter=fps \
    --enable-filter=format \
    --disable-encoders \
    --enable-encoder=libx264 \
    --enable-encoder=aac \
    --disable-parsers \
    --enable-parser=h264 \
    --enable-parser=aac \
    --disable-bsfs \
    --enable-bsf=h264_mp4toannexb \
    --enable-bsf=aac_adtstoasc

    echo "开始编译FFmpeg..."
    make -j$(nproc)  # 使用所有CPU核心进行并行编译
    
    echo "开始安装FFmpeg到输出目录..."
    make install
    
    echo "开始合并所有so文件为libffmpeg-tlp.so..."
    merge_so_files
    
    echo "FFmpeg Android 构建完成!"
    echo "输出目录: $PREFIX"
    echo "合并后的so文件: $PREFIX/lib/libffmpeg-tlp.so"
}

# =================================
# 合并so文件函数
# =================================
function merge_so_files {
    echo "正在合并所有so文件..."
    cd $PREFIX/lib
    
    # 创建一个链接脚本，将所有库合并
    $CC -shared -Wl,--whole-archive \
        libavcodec.so \
        libavformat.so \
        libavutil.so \
        libswscale.so \
        libavfilter.so \
        libswresample.so \
        -Wl,--no-whole-archive \
        -o libffmpeg-tlp.so
    
    echo "so文件合并完成: libffmpeg-tlp.so"
    
    # 显示文件大小信息
    ls -lh libffmpeg-tlp.so

    // 清理多余的文件
    rm -f libavcodec.so libavformat.so libavutil.so libswscale.so libavfilter.so libswresample.so
}

# =================================
# 开始构建
# =================================
echo "开始构建FFmpeg for Android (x86_64)..."
build_android 