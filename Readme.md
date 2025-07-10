# note：本人使用的是android studio的虚拟安卓 架构是x86_64 无法直接在真机上运行



### day1

#### 交叉编译libffmpeg-tlp.so文件

编译脚本在根目录下的`script`中，名字为`buildx86_64.sh`。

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

#### 
