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
    echo "开始配置FFmpeg编译选项（静态库模式）..."

    # 设置编译环境变量，确保所有编译都使用-fPIC
    export CFLAGS="-fPIC -O3"
    export CXXFLAGS="-fPIC -O3"
    export LDFLAGS="-fPIC"

    ./configure \
    --prefix=$PREFIX \
    --cross-prefix=$CROSS_PREFIX \
    --target-os=android \
    --arch=$ARCH \
    --cpu=$CPU \
    --cc=$CC \
    --cxx=$CXX \
    --enable-cross-compile \
    --sysroot=$SYSROOT \
    --extra-ldexeflags=-pie \
    --enable-runtime-cpudetect \
    --enable-static \
    --disable-shared \
    --disable-ffprobe \
    --disable-ffplay \
    --disable-ffmpeg \
    --disable-debug \
    --disable-doc \
    --enable-avfilter \
    --enable-decoders \
    --extra-cflags="-fPIC -O3 -DANDROID -D__ANDROID_API__=$API" \
    --extra-ldflags="-fPIC" \
    --enable-pic \
    ## 因为不知名原因 启用这些优化会编译不了 因此禁用（应该跟虚拟机的CPU模拟有关系）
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

    echo "开始编译FFmpeg..."
    make -j$(nproc)  # 使用所有CPU核心进行并行编译

    echo "开始安装FFmpeg到输出目录..."
    make install

    echo "创建单个共享库libffmpeg-tlp.so..."

    # 创建lib目录（如果不存在）
    mkdir -p $PREFIX/lib

    # 将所有静态库链接为单个共享库，使用更完整的链接选项
    $CC -shared -fPIC -Wl,--soname,libffmpeg-tlp.so \
        -Wl,--no-undefined \
        -Wl,--gc-sections \
        -o $PREFIX/lib/libffmpeg-tlp.so \
        -Wl,--whole-archive \
        $PREFIX/lib/libavcodec.a \
        $PREFIX/lib/libavformat.a \
        $PREFIX/lib/libavutil.a \
        $PREFIX/lib/libavfilter.a \
        $PREFIX/lib/libswresample.a \
        $PREFIX/lib/libswscale.a \
        -Wl,--no-whole-archive \
        -lm -lz -llog -landroid

    # 清理静态库文件
    echo "清理静态库文件..."
    rm -f $PREFIX/lib/*.a

    echo "FFmpeg Android 构建完成!"
    echo "输出目录: $PREFIX"
    echo "生成的单个so文件: $PREFIX/lib/libffmpeg-tlp.so"

    # 显示文件信息
    if [ -f "$PREFIX/lib/libffmpeg-tlp.so" ]; then
        echo "libffmpeg-tlp.so 文件大小: $(du -h $PREFIX/lib/libffmpeg-tlp.so | cut -f1)"
        echo "文件详细信息:"
        ls -la $PREFIX/lib/libffmpeg-tlp.so
    fi
}

# =================================
# 开始构建
# =================================
echo "开始构建FFmpeg for Android (x86_64)..."
build_android