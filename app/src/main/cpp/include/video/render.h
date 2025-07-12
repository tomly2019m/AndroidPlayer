//
// Created by 唐良平 on 7/11/2025.
//

#ifndef ANDROIDPLAYER_VIDEO_RENDER_H
#define ANDROIDPLAYER_VIDEO_RENDER_H

#include <thread>
#include <atomic>
#include <memory>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <unordered_map>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES3/gl3ext.h>
#include <jni.h>

// 包含stb_image.h用于ImageCache析构函数
#include "util/stb_image.h"

extern "C" {
#include "libavutil/frame.h"
}

/**
 * 视频渲染器类 - 负责将YUV帧通过OpenGL ES渲染到Android Surface
 * 运行在独立线程中，通过回调函数从外部队列获取YUV帧并渲染到屏幕
 */
class VideoRender {
public:
    // 渲染器状态枚举
    enum class State {
        IDLE,           // 空闲状态
        PREPARING,      // 准备中（初始化OpenGL）
        RUNNING,        // 运行中
        PAUSED,         // 暂停
        STOPPED,        // 已停止
        ERROR           // 错误状态
    };

    // 图片缓存结构
    struct ImageCache {
        unsigned char* data;
        int width;
        int height;
        int channels;
        std::string path;
        
        ImageCache() : data(nullptr), width(0), height(0), channels(0) {}
        
        ~ImageCache() {
            if (data) {
                stbi_image_free(data);
                data = nullptr;
            }
        }
    };

    // YUV帧数据结构（与解码器保持一致）
    struct YUVFrame {
        uint8_t* y_data;        // Y分量数据
        uint8_t* u_data;        // U分量数据
        uint8_t* v_data;        // V分量数据
        int y_linesize;         // Y分量行大小
        int u_linesize;         // U分量行大小
        int v_linesize;         // V分量行大小
        int width;              // 视频宽度
        int height;             // 视频高度
        int64_t pts;            // 时间戳
        
        YUVFrame() : y_data(nullptr), u_data(nullptr), v_data(nullptr),
                    y_linesize(0), u_linesize(0), v_linesize(0),
                    width(0), height(0), pts(0) {}
    };

    // YUV帧获取回调函数类型（从外部队列获取YUV帧）
    // 返回值：true表示成功获取到帧，false表示队列为空或需要等待
    using YUVFrameGetCallback = std::function<bool(YUVFrame**)>;

    // 渲染完成回调函数类型
    using RenderCompleteCallback = std::function<void(int64_t pts)>;

public:
    VideoRender();
    ~VideoRender();

    // 禁止拷贝和赋值
    VideoRender(const VideoRender&) = delete;
    VideoRender& operator=(const VideoRender&) = delete;

    /**
     * 初始化渲染器
     * @param env JNI环境
     * @param surface Android Surface对象
     * @param width 视频宽度
     * @param height 视频高度
     * @return 是否成功初始化
     */
    bool init(JNIEnv* env, jobject surface, int width, int height);

    /**
     * 启动渲染线程
     * @return 是否成功启动
     */
    bool start();

    /**
     * 停止渲染线程
     */
    void stop();

    /**
     * 暂停渲染
     */
    void pause();

    /**
     * 恢复渲染
     */
    void resume();

    /**
     * 获取当前状态
     * @return 当前状态
     */
    State getState() const;

    /**
     * 是否正在运行
     * @return 运行状态
     */
    bool isRunning() const;

    /**
     * 设置YUV帧获取回调（从外部队列获取帧）
     * @param callback 回调函数
     */
    void setYUVFrameGetCallback(YUVFrameGetCallback callback);

    /**
     * 设置渲染完成回调
     * @param callback 回调函数
     */
    void setRenderCompleteCallback(RenderCompleteCallback callback);

    /**
     * 获取渲染统计信息
     */
    int64_t getRenderedFrameCount() const;
    int64_t getDroppedFrameCount() const;

    /**
     * 设置视频尺寸（支持动态调整）
     * @param width 新的宽度
     * @param height 新的高度
     */
    void setVideoSize(int width, int height);

    /**
     * 设置视频时间基和帧率信息
     * @param time_base 视频流时间基
     * @param frame_rate 视频帧率
     */
    void setVideoTiming(AVRational time_base, AVRational frame_rate);

    /**
     * 重置渲染状态（用于seek操作）
     */
    void resetTiming();

    /**
     * 设置水印
     * @param watermark_path 水印图片路径
     * @param x 水印X坐标（0.0-1.0，相对于视频宽度的比例）
     * @param y 水印Y坐标（0.0-1.0，相对于视频高度的比例）
     * @param scale 水印缩放比例（0.0-1.0）
     * @param alpha 水印透明度（0.0-1.0）
     * @return 是否成功设置
     */
    bool setWatermark(const char* watermark_path, float x = 0.8f, float y = 0.8f, float scale = 0.2f, float alpha = 0.8f);

    /**
     * 清除水印
     */
    void clearWatermark();

    /**
     * 是否启用水印
     * @return 水印状态
     */
    bool isWatermarkEnabled() const;

    /**
     * 设置播放速度
     * @param speed 播放速度 (0.25-4.0)
     */
    void setPlaybackSpeed(float speed);

    /**
     * 获取播放速度
     * @return 当前播放速度
     */
    float getPlaybackSpeed() const;



private:
    /**
     * 渲染线程主函数
     */
    void renderThreadFunc();

    /**
     * 初始化EGL环境
     * @return 是否成功
     */
    bool initEGL();

    /**
     * 初始化OpenGL ES环境
     * @return 是否成功
     */
    bool initOpenGL();

    /**
     * 创建并编译着色器程序
     * @return 是否成功
     */
    bool createShaderProgram();

    /**
     * 创建YUV纹理
     * @return 是否成功
     */
    bool createYUVTextures();

    /**
     * 更新YUV纹理数据
     * @param frame YUV帧数据
     * @return 是否成功
     */
    bool updateYUVTextures(const YUVFrame& frame);

    /**
     * 执行OpenGL渲染
     * @return 是否成功
     */
    bool performRender();

    /**
     * 清理OpenGL资源
     */
    void cleanupOpenGL();

    /**
     * 清理EGL资源
     */
    void cleanupEGL();

    /**
     * 清理所有资源
     */
    void cleanup();

    /**
     * 设置状态
     * @param new_state 新状态
     */
    void setState(State new_state);

    /**
     * 编译着色器
     * @param type 着色器类型
     * @param source 着色器源代码
     * @return 着色器ID
     */
    GLuint compileShader(GLenum type, const char* source);

    /**
     * 链接着色器程序
     * @param vertex_shader 顶点着色器ID
     * @param fragment_shader 片段着色器ID
     * @return 程序ID
     */
    GLuint linkProgram(GLuint vertex_shader, GLuint fragment_shader);

    /**
     * 检查OpenGL错误
     * @param operation 操作名称
     * @return 是否有错误
     */
    bool checkGLError(const char* operation);

    /**
     * 从外部队列获取YUV帧
     * @param frame 输出帧指针
     * @return 是否成功获取
     */
    bool getYUVFrameFromQueue(YUVFrame** frame);

    /**
     * 加载水印图片
     * @param watermark_path 水印图片路径
     * @return 是否成功加载
     */
    bool loadWatermarkImage(const char* watermark_path);

    /**
     * 创建水印纹理
     * @return 是否成功
     */
    bool createWatermarkTexture();

    /**
     * 渲染水印
     * @return 是否成功
     */
    bool renderWatermark();

    /**
     * 清理水印资源
     */
    void cleanupWatermark();

    /**
     * 从缓存中获取图片数据
     * @param path 图片路径
     * @return 图片缓存指针，如果不存在则返回nullptr
     */
    static std::shared_ptr<ImageCache> getImageFromCache(const std::string& path);

    /**
     * 将图片数据添加到缓存
     * @param path 图片路径
     * @param cache 图片缓存
     */
    static void addImageToCache(const std::string& path, std::shared_ptr<ImageCache> cache);

    /**
     * 清理图片缓存
     */
    static void clearImageCache();



private:
    // 基本状态
    std::atomic<State> state_;                      // 当前状态
    std::atomic<bool> should_stop_;                 // 停止标志
    std::atomic<bool> should_pause_;                // 暂停标志
    
    // 视频参数
    int video_width_;                               // 视频宽度
    int video_height_;                              // 视频高度
    std::atomic<bool> size_changed_;                // 尺寸变化标志

    // 视频参数（保留用于其他目的）
    AVRational video_time_base_;                    // 视频流时间基
    AVRational video_frame_rate_;                   // 视频帧率
    
    // 视频时间同步控制
    std::chrono::steady_clock::time_point start_time_; // 播放开始时间
    std::atomic<int64_t> last_frame_pts_;           // 上一帧的PTS
    std::atomic<bool> timing_initialized_;          // 时间同步是否已初始化
    double frame_duration_ms_;                      // 当前帧间时长（毫秒，已考虑速度）
    double base_frame_duration_ms_;                 // 原始帧间时长（毫秒，不考虑速度）
    std::atomic<float> playback_speed_;             // 播放速度 (0.25-4.0)

    // 线程控制
    std::unique_ptr<std::thread> render_thread_;    // 渲染线程
    mutable std::mutex state_mutex_;
    std::condition_variable pause_cv_;
    
    // Surface和窗口
    ANativeWindow* native_window_;                  // 原生窗口
    jobject surface_ref_;                           // Surface全局引用
    JavaVM* java_vm_;                               // Java虚拟机指针

    // EGL相关
    EGLDisplay egl_display_;                        // EGL显示
    EGLConfig egl_config_;                          // EGL配置
    EGLContext egl_context_;                        // EGL上下文
    EGLSurface egl_surface_;                        // EGL表面

    // OpenGL ES相关
    GLuint shader_program_;                         // 着色器程序
    GLuint vertex_shader_;                          // 顶点着色器
    GLuint fragment_shader_;                        // 片段着色器
    GLuint vbo_;                                    // 顶点缓冲对象
    GLuint vao_;                                    // 顶点数组对象

    // 纹理相关
    GLuint y_texture_;                              // Y分量纹理
    GLuint u_texture_;                              // U分量纹理
    GLuint v_texture_;                              // V分量纹理

    // 着色器变量位置
    GLint position_location_;                       // 位置属性位置
    GLint texcoord_location_;                       // 纹理坐标属性位置
    GLint y_texture_location_;                      // Y纹理uniform位置
    GLint u_texture_location_;                      // U纹理uniform位置
    GLint v_texture_location_;                      // V纹理uniform位置

    // 水印相关
    bool watermark_enabled_;                        // 水印是否启用
    GLuint watermark_texture_;                      // 水印纹理
    GLuint watermark_shader_program_;               // 水印着色器程序
    GLuint watermark_vertex_shader_;                // 水印顶点着色器
    GLuint watermark_fragment_shader_;              // 水印片段着色器
    GLuint watermark_vbo_;                          // 水印顶点缓冲对象
    GLint watermark_position_location_;             // 水印位置属性位置
    GLint watermark_texcoord_location_;             // 水印纹理坐标属性位置
    GLint watermark_texture_location_;              // 水印纹理uniform位置
    GLint watermark_alpha_location_;                // 水印透明度uniform位置
    float watermark_x_, watermark_y_;               // 水印位置
    float watermark_scale_;                         // 水印缩放比例
    float watermark_alpha_;                         // 水印透明度
    std::shared_ptr<ImageCache> watermark_cache_;   // 水印图片缓存
    std::string watermark_path_;                    // 水印图片路径
    
    // 静态图片缓存（所有VideoRender实例共享）
    static std::unordered_map<std::string, std::shared_ptr<ImageCache>> image_cache_map_;
    static std::mutex image_cache_mutex_;           // 图片缓存互斥锁

    // 回调函数
    YUVFrameGetCallback yuv_frame_get_callback_;    // YUV帧获取回调
    RenderCompleteCallback render_complete_callback_; // 渲染完成回调

    // 统计信息
    std::atomic<int64_t> rendered_frame_count_;     // 已渲染帧数
    std::atomic<int64_t> dropped_frame_count_;      // 丢弃帧数



    // 着色器源代码
    static const char* vertex_shader_source_;       // 顶点着色器源代码
    static const char* fragment_shader_source_;     // 片段着色器源代码
    static const char* watermark_vertex_shader_source_; // 水印顶点着色器源代码
    static const char* watermark_fragment_shader_source_; // 水印片段着色器源代码
};

#endif //ANDROIDPLAYER_VIDEO_RENDER_H
