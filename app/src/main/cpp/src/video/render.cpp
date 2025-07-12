//
// Created by 唐良平 on 7/11/2025.
//

#include "video/render.h"
#include "log.h"
#include <string>
#include <chrono>
#include <cstring>

// stb_image实现在stb_image_wrapper.cpp中
#include "util/stb_image.h"

#define TAG "VideoRender"

// 静态成员变量定义
std::unordered_map<std::string, std::shared_ptr<VideoRender::ImageCache>> VideoRender::image_cache_map_;
std::mutex VideoRender::image_cache_mutex_;

// 顶点着色器源代码 (OpenGL ES 3.0)
const char* VideoRender::vertex_shader_source_ = R"(#version 300 es
in vec4 a_position;
in vec2 a_texcoord;
out vec2 v_texcoord;

void main() {
    gl_Position = a_position;
    v_texcoord = a_texcoord;
}
)";

// 片段着色器源代码 - YUV420P到RGB转换 (OpenGL ES 3.0)
const char* VideoRender::fragment_shader_source_ = R"(#version 300 es
precision mediump float;
in vec2 v_texcoord;
uniform sampler2D y_texture;
uniform sampler2D u_texture;
uniform sampler2D v_texture;

out vec4 fragColor;

void main() {
    float y = texture(y_texture, v_texcoord).r;
    float u = texture(u_texture, v_texcoord).r - 0.5;
    float v = texture(v_texture, v_texcoord).r - 0.5;
    
    // YUV to RGB conversion matrix (ITU-R BT.601)
    float r = y + 1.402 * v;
    float g = y - 0.344 * u - 0.714 * v;
    float b = y + 1.772 * u;
    
    fragColor = vec4(r, g, b, 1.0);
}
)";

// 水印顶点着色器源代码 (OpenGL ES 2.0兼容)
const char* VideoRender::watermark_vertex_shader_source_ = R"(
attribute vec4 a_position;
attribute vec2 a_texcoord;
varying vec2 v_texcoord;

void main() {
    gl_Position = a_position;
    v_texcoord = a_texcoord;
}
)";

// 水印片段着色器源代码 (OpenGL ES 2.0兼容)
const char* VideoRender::watermark_fragment_shader_source_ = R"(
precision mediump float;
varying vec2 v_texcoord;
uniform sampler2D watermark_texture;
uniform float alpha;

void main() {
    vec4 texColor = texture2D(watermark_texture, v_texcoord);
    gl_FragColor = vec4(texColor.rgb, texColor.a * alpha);
}
)";

// 构造函数
VideoRender::VideoRender() 
    : state_(State::IDLE)
    , should_stop_(false)
    , should_pause_(false)
    , video_width_(0)
    , video_height_(0)
    , size_changed_(false)
    , video_time_base_({0, 1})
    , video_frame_rate_({25, 1})
    , render_thread_(nullptr)
    , start_time_(std::chrono::steady_clock::now())
    , last_frame_pts_(0)
    , timing_initialized_(false)
    , frame_duration_ms_(40.0) // 默认25fps = 40ms/帧
    , base_frame_duration_ms_(40.0) // 默认25fps = 40ms/帧
    , playback_speed_(1.0f)
    , native_window_(nullptr)
    , surface_ref_(nullptr)
    , java_vm_(nullptr)
    , egl_display_(EGL_NO_DISPLAY)
    , egl_config_(nullptr)
    , egl_context_(EGL_NO_CONTEXT)
    , egl_surface_(EGL_NO_SURFACE)
    , shader_program_(0)
    , vertex_shader_(0)
    , fragment_shader_(0)
    , vbo_(0)
    , vao_(0)
    , y_texture_(0)
    , u_texture_(0)
    , v_texture_(0)
    , position_location_(-1)
    , texcoord_location_(-1)
    , y_texture_location_(-1)
    , u_texture_location_(-1)
    , v_texture_location_(-1)
    , watermark_enabled_(false)
    , watermark_texture_(0)
    , watermark_shader_program_(0)
    , watermark_vertex_shader_(0)
    , watermark_fragment_shader_(0)
    , watermark_vbo_(0)
    , watermark_position_location_(-1)
    , watermark_texcoord_location_(-1)
    , watermark_texture_location_(-1)
    , watermark_alpha_location_(-1)
    , watermark_x_(0.8f)
    , watermark_y_(0.8f)
    , watermark_scale_(0.2f)
    , watermark_alpha_(0.8f)
    , watermark_cache_(nullptr)
    , watermark_path_("")
    , yuv_frame_get_callback_(nullptr)
    , render_complete_callback_(nullptr)
    , rendered_frame_count_(0)
    , dropped_frame_count_(0) {
    
    LOGI(TAG, "VideoRender created");
}

// 析构函数
VideoRender::~VideoRender() {
    stop();
    cleanup();
    // 清理水印缓存引用
    watermark_cache_.reset();
    LOGI(TAG, "VideoRender destroyed");
}

// 初始化渲染器
bool VideoRender::init(JNIEnv* env, jobject surface, int width, int height) {
    LOGI(TAG, "Initializing VideoRender with size: %dx%d", width, height);
    
    if (state_ != State::IDLE) {
        LOGW(TAG, "VideoRender not in IDLE state");
        return false;
    }
    
    setState(State::PREPARING);
    
    // 保存视频尺寸
    video_width_ = width;
    video_height_ = height;
    
    // 获取JavaVM指针
    if (env->GetJavaVM(&java_vm_) != JNI_OK) {
        LOGE(TAG, "Failed to get JavaVM");
        setState(State::ERROR);
        return false;
    }
    
    // 创建Surface的全局引用
    surface_ref_ = env->NewGlobalRef(surface);
    if (surface_ref_ == nullptr) {
        LOGE(TAG, "Failed to create global reference for surface");
        setState(State::ERROR);
        return false;
    }
    
    // 获取ANativeWindow
    native_window_ = ANativeWindow_fromSurface(env, surface_ref_);
    if (native_window_ == nullptr) {
        LOGE(TAG, "Failed to get ANativeWindow from surface");
        setState(State::ERROR);
        return false;
    }
    
    setState(State::IDLE);
    LOGI(TAG, "VideoRender initialized successfully");
    return true;
}

// 启动渲染线程
bool VideoRender::start() {
    LOGI(TAG, "Starting VideoRender");
    
    if (state_ != State::IDLE) {
        LOGW(TAG, "VideoRender not in IDLE state");
        return false;
    }
    
    should_stop_ = false;
    should_pause_ = false;
    
    try {
        // 创建渲染线程
        render_thread_ = std::make_unique<std::thread>(&VideoRender::renderThreadFunc, this);
        setState(State::RUNNING);
        LOGI(TAG, "VideoRender started successfully");
        return true;
    } catch (const std::exception& e) {
        LOGE(TAG, "Failed to start render thread: %s", e.what());
        setState(State::ERROR);
        return false;
    }
}

// 停止渲染线程
void VideoRender::stop() {
    LOGI(TAG, "Stopping VideoRender");
    
    if (state_ == State::STOPPED || state_ == State::IDLE) {
        LOGW(TAG, "VideoRender already stopped");
        return;
    }
    
    // 设置停止标志
    should_stop_ = true;
    
    // 唤醒可能在等待的线程
    pause_cv_.notify_all();
    
    // 等待线程结束
    if (render_thread_ && render_thread_->joinable()) {
        render_thread_->join();
        render_thread_.reset();
    }
    
    setState(State::STOPPED);
    LOGI(TAG, "VideoRender stopped");
}

// 暂停渲染
void VideoRender::pause() {
    LOGI(TAG, "Pausing VideoRender");
    
    if (state_ != State::RUNNING) {
        LOGW(TAG, "VideoRender not in RUNNING state");
        return;
    }
    
    should_pause_ = true;
    setState(State::PAUSED);
    LOGI(TAG, "VideoRender paused");
}

// 恢复渲染
void VideoRender::resume() {
    LOGI(TAG, "Resuming VideoRender");
    
    if (state_ != State::PAUSED) {
        LOGW(TAG, "VideoRender not in PAUSED state");
        return;
    }
    
    should_pause_ = false;
    setState(State::RUNNING);
    pause_cv_.notify_all();
    LOGI(TAG, "VideoRender resumed");
}

// 获取当前状态
VideoRender::State VideoRender::getState() const {
    return state_;
}

// 是否正在运行
bool VideoRender::isRunning() const {
    State current_state = state_;
    return current_state == State::RUNNING || current_state == State::PAUSED;
}

// 设置YUV帧获取回调
void VideoRender::setYUVFrameGetCallback(YUVFrameGetCallback callback) {
    yuv_frame_get_callback_ = callback;
    LOGI(TAG, "YUV frame get callback set");
}

// 设置渲染完成回调
void VideoRender::setRenderCompleteCallback(RenderCompleteCallback callback) {
    render_complete_callback_ = callback;
}

// 获取已渲染帧数
int64_t VideoRender::getRenderedFrameCount() const {
    return rendered_frame_count_;
}

// 获取丢弃帧数
int64_t VideoRender::getDroppedFrameCount() const {
    return dropped_frame_count_;
}

// 设置视频尺寸（支持动态调整）
void VideoRender::setVideoSize(int width, int height) {
    if (width <= 0 || height <= 0) {
        LOGW(TAG, "Invalid video size: %dx%d", width, height);
        return;
    }
    
    video_width_ = width;
    video_height_ = height;
    size_changed_ = true;
    
    LOGI(TAG, "Video size changed to: %dx%d", width, height);
}

// 设置视频时间基和帧率信息
void VideoRender::setVideoTiming(AVRational time_base, AVRational frame_rate) {
    video_time_base_ = time_base;
    video_frame_rate_ = frame_rate;
    
    // 计算原始帧间时长（毫秒）
    if (frame_rate.num > 0 && frame_rate.den > 0) {
        base_frame_duration_ms_ = (1000.0 * frame_rate.den) / frame_rate.num;
    } else {
        base_frame_duration_ms_ = 40.0; // 默认25fps
    }
    
    // 根据当前播放速度计算实际帧间时长
    float current_speed = playback_speed_.load();
    frame_duration_ms_ = base_frame_duration_ms_ / current_speed;
    
    LOGI(TAG, "Video timing set - time_base: %d/%d, frame_rate: %d/%d, base_duration: %.2fms, current_duration: %.2fms (speed: %.2fx)", 
         time_base.num, time_base.den, frame_rate.num, frame_rate.den, 
         base_frame_duration_ms_, frame_duration_ms_, current_speed);
}

// 重置渲染状态（用于seek操作）
void VideoRender::resetTiming() {
    LOGI(TAG, "Resetting VideoRender timing for seek operation");
    
    // 重置时间同步状态
    timing_initialized_ = false;
    last_frame_pts_ = 0;
    start_time_ = std::chrono::steady_clock::now();
    
    LOGI(TAG, "VideoRender timing reset completed");
}

// 渲染线程主函数
void VideoRender::renderThreadFunc() {
    LOGI(TAG, "Render thread started");
    
    // 初始化EGL和OpenGL
    if (!initEGL()) {
        LOGE(TAG, "Failed to initialize EGL");
        setState(State::ERROR);
        return;
    }
    
    if (!initOpenGL()) {
        LOGE(TAG, "Failed to initialize OpenGL");
        setState(State::ERROR);
        return;
    }
    
    // 主渲染循环
    while (!should_stop_) {
        // 检查暂停状态
        if (should_pause_) {
            std::unique_lock<std::mutex> lock(state_mutex_);
            pause_cv_.wait(lock, [this] { return !should_pause_ || should_stop_; });
            continue;
        }
        
        // 从外部队列获取YUV帧
        YUVFrame* frame = nullptr;
        if (!getYUVFrameFromQueue(&frame)) {
            // 队列为空，短暂休眠避免空转
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        
        // 检查帧数据是否有效
        if (!frame || !frame->y_data || !frame->u_data || !frame->v_data) {
            LOGW(TAG, "Invalid YUV frame data");
            dropped_frame_count_++;
            // 释放无效帧的内存
            if (frame) {
                delete[] frame->y_data;
                delete[] frame->u_data;
                delete[] frame->v_data;
                delete frame;
            }
            continue;
        }
        
        // 处理尺寸变化
        if (size_changed_ || frame->width != video_width_ || frame->height != video_height_) {
            // 更新视频尺寸
            video_width_ = frame->width;
            video_height_ = frame->height;
            
            // 重新设置窗口大小
            if (native_window_) {
                ANativeWindow_setBuffersGeometry(native_window_, 
                                                video_width_, video_height_, 
                                                WINDOW_FORMAT_RGBA_8888);
            }
            
            // 重新创建纹理
            createYUVTextures();
            size_changed_ = false;
        }
        
        // 视频自己的时间同步逻辑
        bool should_render = true;
        
        if (frame->pts != AV_NOPTS_VALUE) {
            if (!timing_initialized_) {
                // 第一帧，初始化时间同步
                start_time_ = std::chrono::steady_clock::now();
                last_frame_pts_ = frame->pts;  // 记录第一帧的PTS作为基准
                timing_initialized_ = true;
                LOGI(TAG, "Video timing initialized with first frame PTS: %lld", (long long)frame->pts);
            } else {
                // 计算当前帧相对于第一帧的时间差
                double target_seconds = 0.0;
                if (video_time_base_.den > 0) {
                    target_seconds = (double)(frame->pts - last_frame_pts_.load()) 
                                   * video_time_base_.num / video_time_base_.den;
                } else {
                    // 如果没有时间基，使用帧率估算
                    target_seconds = frame_duration_ms_ / 1000.0;
                }
                
                // 计算从开始播放到现在的实际时间
                auto current_time = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(current_time - start_time_);
                double elapsed_seconds = elapsed.count() / 1000.0;
                
                // 如果当前帧太早，需要等待
                if (target_seconds > elapsed_seconds) {
                    double wait_time = target_seconds - elapsed_seconds;
                    if (wait_time > 0 && wait_time < 0.1) { // 最多等待100ms
                        int wait_ms = static_cast<int>(wait_time * 1000);
                        LOGD(TAG, "Video frame early, waiting %dms (frame should show at %.3fs, now %.3fs)", 
                             wait_ms, target_seconds, elapsed_seconds);
                        std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms));
                    }
                }
            }
        }
        
        if (should_render) {
            // 更新纹理并渲染
            if (updateYUVTextures(*frame) && performRender()) {
                rendered_frame_count_++;
                
                // 调用渲染完成回调
                if (render_complete_callback_) {
                    render_complete_callback_(frame->pts);
                }
            } else {
                dropped_frame_count_++;
            }
        }
        
        // 渲染完成后释放YUV帧内存
        delete[] frame->y_data;
        delete[] frame->u_data;
        delete[] frame->v_data;
        delete frame;
    }
    
    // 清理资源
    cleanupOpenGL();
    cleanupEGL();
    
    LOGI(TAG, "Render thread finished, rendered frames: %ld, dropped frames: %ld",
         (long)rendered_frame_count_.load(), (long)dropped_frame_count_.load());
}

// 初始化EGL环境
bool VideoRender::initEGL() {
    // 获取EGL显示
    egl_display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (egl_display_ == EGL_NO_DISPLAY) {
        LOGE(TAG, "Failed to get EGL display");
        return false;
    }
    
    // 初始化EGL
    if (!eglInitialize(egl_display_, nullptr, nullptr)) {
        LOGE(TAG, "Failed to initialize EGL");
        return false;
    }
    
    // 配置EGL (OpenGL ES 3.0)
    const EGLint config_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    
    EGLint num_configs;
    if (!eglChooseConfig(egl_display_, config_attribs, &egl_config_, 1, &num_configs)) {
        LOGE(TAG, "Failed to choose EGL config");
        return false;
    }
    
    // 创建EGL上下文 (OpenGL ES 3.0)
    const EGLint context_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    
    egl_context_ = eglCreateContext(egl_display_, egl_config_, EGL_NO_CONTEXT, context_attribs);
    if (egl_context_ == EGL_NO_CONTEXT) {
        LOGE(TAG, "Failed to create EGL context");
        return false;
    }
    
    // 创建EGL表面
    egl_surface_ = eglCreateWindowSurface(egl_display_, egl_config_, native_window_, nullptr);
    if (egl_surface_ == EGL_NO_SURFACE) {
        LOGE(TAG, "Failed to create EGL surface");
        return false;
    }
    
    // 绑定当前上下文
    if (!eglMakeCurrent(egl_display_, egl_surface_, egl_surface_, egl_context_)) {
        LOGE(TAG, "Failed to make EGL context current");
        return false;
    }
    
    LOGI(TAG, "EGL initialized successfully");
    return true;
}

// 初始化OpenGL ES环境
bool VideoRender::initOpenGL() {
    LOGI(TAG, "Initializing OpenGL ES 3.0");
    
    // 创建着色器程序
    if (!createShaderProgram()) {
        LOGE(TAG, "Failed to create shader program");
        return false;
    }
    
    // 创建YUV纹理
    if (!createYUVTextures()) {
        LOGE(TAG, "Failed to create YUV textures");
        return false;
    }
    
    // 设置顶点数据
    const float vertices[] = {
        // 位置         纹理坐标
        -1.0f, -1.0f,  0.0f, 1.0f,  // 左下
         1.0f, -1.0f,  1.0f, 1.0f,  // 右下
        -1.0f,  1.0f,  0.0f, 0.0f,  // 左上
         1.0f,  1.0f,  1.0f, 0.0f   // 右上
    };
    
    // 创建顶点缓冲对象
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    if (!checkGLError("Create VBO")) {
        return false;
    }
    
    // 获取着色器变量位置
    position_location_ = glGetAttribLocation(shader_program_, "a_position");
    texcoord_location_ = glGetAttribLocation(shader_program_, "a_texcoord");
    y_texture_location_ = glGetUniformLocation(shader_program_, "y_texture");
    u_texture_location_ = glGetUniformLocation(shader_program_, "u_texture");
    v_texture_location_ = glGetUniformLocation(shader_program_, "v_texture");
    
    if (position_location_ == -1 || texcoord_location_ == -1 || 
        y_texture_location_ == -1 || u_texture_location_ == -1 || 
        v_texture_location_ == -1) {
        LOGE(TAG, "Failed to get shader variable locations");
        return false;
    }
    
    // 设置清屏颜色
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    
    LOGI(TAG, "OpenGL ES 3.0 initialized successfully");
    return true;
}

// 创建并编译着色器程序
bool VideoRender::createShaderProgram() {
    // 编译顶点着色器
    vertex_shader_ = compileShader(GL_VERTEX_SHADER, vertex_shader_source_);
    if (vertex_shader_ == 0) {
        LOGE(TAG, "Failed to compile vertex shader");
        return false;
    }
    
    // 编译片段着色器
    fragment_shader_ = compileShader(GL_FRAGMENT_SHADER, fragment_shader_source_);
    if (fragment_shader_ == 0) {
        LOGE(TAG, "Failed to compile fragment shader");
        return false;
    }
    
    // 链接程序
    shader_program_ = linkProgram(vertex_shader_, fragment_shader_);
    if (shader_program_ == 0) {
        LOGE(TAG, "Failed to link shader program");
        return false;
    }
    
    return true;
}

// 创建YUV纹理
bool VideoRender::createYUVTextures() {
    // 删除旧纹理
    if (y_texture_ != 0) {
        glDeleteTextures(1, &y_texture_);
        glDeleteTextures(1, &u_texture_);
        glDeleteTextures(1, &v_texture_);
    }
    
    // 创建Y纹理
    glGenTextures(1, &y_texture_);
    glBindTexture(GL_TEXTURE_2D, y_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, video_width_, video_height_, 
                 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, nullptr);
    
    // 创建U纹理
    glGenTextures(1, &u_texture_);
    glBindTexture(GL_TEXTURE_2D, u_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, video_width_ / 2, video_height_ / 2, 
                 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, nullptr);
    
    // 创建V纹理
    glGenTextures(1, &v_texture_);
    glBindTexture(GL_TEXTURE_2D, v_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, video_width_ / 2, video_height_ / 2, 
                 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, nullptr);
    
    if (!checkGLError("Create YUV textures")) {
        return false;
    }
    
    LOGI(TAG, "YUV textures created successfully");
    return true;
}

// 更新YUV纹理数据
bool VideoRender::updateYUVTextures(const YUVFrame& frame) {
    // 更新Y纹理
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, y_texture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.width, frame.height,
                    GL_LUMINANCE, GL_UNSIGNED_BYTE, frame.y_data);
    
    // 更新U纹理
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, u_texture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.width / 2, frame.height / 2,
                    GL_LUMINANCE, GL_UNSIGNED_BYTE, frame.u_data);
    
    // 更新V纹理
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, v_texture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.width / 2, frame.height / 2,
                    GL_LUMINANCE, GL_UNSIGNED_BYTE, frame.v_data);
    
    return checkGLError("Update YUV textures");
}

// 执行OpenGL渲染
bool VideoRender::performRender() {
    // 清屏
    glClear(GL_COLOR_BUFFER_BIT);
    
    // 使用着色器程序
    glUseProgram(shader_program_);
    
    // 绑定纹理
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, y_texture_);
    glUniform1i(y_texture_location_, 0);
    
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, u_texture_);
    glUniform1i(u_texture_location_, 1);
    
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, v_texture_);
    glUniform1i(v_texture_location_, 2);
    
    // 绑定顶点数据
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glVertexAttribPointer(position_location_, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(position_location_);
    
    glVertexAttribPointer(texcoord_location_, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), 
                         (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(texcoord_location_);
    
    // 绘制
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    
    // 渲染水印（如果启用）
    if (watermark_enabled_) {
        // 如果水印纹理还没有创建，在渲染线程中创建
        if (watermark_texture_ == 0 && watermark_cache_ && watermark_cache_->data) {
            LOGI(TAG, "Creating watermark texture in render thread");
            if (!createWatermarkTexture()) {
                LOGE(TAG, "Failed to create watermark texture in render thread");
                watermark_enabled_ = false; // 禁用水印以避免重复尝试
            }
        }
        
        if (watermark_texture_ != 0 && watermark_shader_program_ != 0) {
            if (!renderWatermark()) {
                LOGW(TAG, "Failed to render watermark");
            }
        }
    }
    
    // 交换缓冲区
    if (!eglSwapBuffers(egl_display_, egl_surface_)) {
        LOGE(TAG, "Failed to swap EGL buffers");
        return false;
    }
    
    return checkGLError("Render");
}

// 编译着色器
GLuint VideoRender::compileShader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    if (shader == 0) {
        LOGE(TAG, "Failed to create shader");
        return 0;
    }
    
    // 输出着色器源代码用于调试
    const char* shader_type_str = (type == GL_VERTEX_SHADER) ? "VERTEX" : "FRAGMENT";
    LOGI(TAG, "Compiling %s shader source:\n%s", shader_type_str, source);
    
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    
    // 检查编译状态
    GLint compiled;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        GLint info_length;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &info_length);
        if (info_length > 0) {
            char* info_log = new char[info_length];
            glGetShaderInfoLog(shader, info_length, nullptr, info_log);
            LOGE(TAG, "Shader compile error (%s): %s", shader_type_str, info_log);
            LOGE(TAG, "Failed shader source:\n%s", source);
            delete[] info_log;
        } else {
            LOGE(TAG, "Shader compile failed but no error log available");
        }
        glDeleteShader(shader);
        return 0;
    }
    
    LOGI(TAG, "%s shader compiled successfully", shader_type_str);
    return shader;
}

// 链接着色器程序
GLuint VideoRender::linkProgram(GLuint vertex_shader, GLuint fragment_shader) {
    GLuint program = glCreateProgram();
    if (program == 0) {
        LOGE(TAG, "Failed to create program");
        return 0;
    }
    
    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glLinkProgram(program);
    
    // 检查链接状态
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint info_length;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &info_length);
        if (info_length > 0) {
            char* info_log = new char[info_length];
            glGetProgramInfoLog(program, info_length, nullptr, info_log);
            LOGE(TAG, "Program link error: %s", info_log);
            delete[] info_log;
        }
        glDeleteProgram(program);
        return 0;
    }
    
    return program;
}

// 检查OpenGL错误
bool VideoRender::checkGLError(const char* operation) {
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        LOGE(TAG, "OpenGL error after %s: 0x%x", operation, error);
        return false;
    }
    return true;
}

// 从外部队列获取YUV帧
bool VideoRender::getYUVFrameFromQueue(YUVFrame** frame) {
    if (!yuv_frame_get_callback_) {
        return false;
    }
    
    return yuv_frame_get_callback_(frame);
}

// 清理OpenGL资源
void VideoRender::cleanupOpenGL() {
    if (y_texture_ != 0) {
        glDeleteTextures(1, &y_texture_);
        glDeleteTextures(1, &u_texture_);
        glDeleteTextures(1, &v_texture_);
        y_texture_ = u_texture_ = v_texture_ = 0;
    }
    
    if (vbo_ != 0) {
        glDeleteBuffers(1, &vbo_);
        vbo_ = 0;
    }
    
    if (shader_program_ != 0) {
        glDeleteProgram(shader_program_);
        shader_program_ = 0;
    }
    
    if (vertex_shader_ != 0) {
        glDeleteShader(vertex_shader_);
        vertex_shader_ = 0;
    }
    
    if (fragment_shader_ != 0) {
        glDeleteShader(fragment_shader_);
        fragment_shader_ = 0;
    }
    
    // 清理水印资源
    cleanupWatermark();
    
    LOGI(TAG, "OpenGL resources cleaned up");
}

// 清理EGL资源
void VideoRender::cleanupEGL() {
    if (egl_display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(egl_display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        
        if (egl_surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(egl_display_, egl_surface_);
            egl_surface_ = EGL_NO_SURFACE;
        }
        
        if (egl_context_ != EGL_NO_CONTEXT) {
            eglDestroyContext(egl_display_, egl_context_);
            egl_context_ = EGL_NO_CONTEXT;
        }
        
        eglTerminate(egl_display_);
        egl_display_ = EGL_NO_DISPLAY;
    }
    
    LOGI(TAG, "EGL resources cleaned up");
}

// 清理所有资源
void VideoRender::cleanup() {
    // 清理ANativeWindow
    if (native_window_ != nullptr) {
        ANativeWindow_release(native_window_);
        native_window_ = nullptr;
    }
    
    // 清理Surface全局引用
    if (surface_ref_ != nullptr && java_vm_ != nullptr) {
        JNIEnv* env;
        if (java_vm_->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) {
            env->DeleteGlobalRef(surface_ref_);
        }
        surface_ref_ = nullptr;
    }
    
    LOGI(TAG, "VideoRender resources cleaned up");
}

// 设置状态
void VideoRender::setState(State new_state) {
    state_ = new_state;
    LOGI(TAG, "VideoRender state changed to: %d", static_cast<int>(new_state));
}

// 图片缓存管理方法实现

// 从缓存中获取图片数据
std::shared_ptr<VideoRender::ImageCache> VideoRender::getImageFromCache(const std::string& path) {
    std::lock_guard<std::mutex> lock(image_cache_mutex_);
    auto it = image_cache_map_.find(path);
    if (it != image_cache_map_.end()) {
        LOGI(TAG, "Found image in cache: %s", path.c_str());
        return it->second;
    }
    return nullptr;
}

// 将图片数据添加到缓存
void VideoRender::addImageToCache(const std::string& path, std::shared_ptr<ImageCache> cache) {
    std::lock_guard<std::mutex> lock(image_cache_mutex_);
    image_cache_map_[path] = cache;
    LOGI(TAG, "Added image to cache: %s (%dx%d, %d channels)", 
         path.c_str(), cache->width, cache->height, cache->channels);
}

// 清理图片缓存
void VideoRender::clearImageCache() {
    std::lock_guard<std::mutex> lock(image_cache_mutex_);
    image_cache_map_.clear();
    LOGI(TAG, "Image cache cleared");
}

// 水印相关方法实现

// 设置水印
bool VideoRender::setWatermark(const char* watermark_path, float x, float y, float scale, float alpha) {
    if (!watermark_path || strlen(watermark_path) == 0) {
        LOGE(TAG, "Invalid watermark path");
        return false;
    }
    
    LOGI(TAG, "Setting watermark: %s, pos:(%.2f,%.2f), scale:%.2f, alpha:%.2f", 
         watermark_path, x, y, scale, alpha);
    
    // 保存水印参数
    watermark_x_ = x;
    watermark_y_ = y;
    watermark_scale_ = scale;
    watermark_alpha_ = alpha;
    watermark_path_ = watermark_path;
    
    // 加载水印图片
    if (!loadWatermarkImage(watermark_path)) {
        LOGE(TAG, "Failed to load watermark image");
        return false;
    }
    
    // 标记水印已启用，纹理将在渲染线程中创建
    watermark_enabled_ = true;
    LOGI(TAG, "Watermark parameters set, texture will be created in render thread");
    return true;
}

// 清除水印
void VideoRender::clearWatermark() {
    LOGI(TAG, "Clearing watermark");
    watermark_enabled_ = false;
    cleanupWatermark();
}

// 是否启用水印
bool VideoRender::isWatermarkEnabled() const {
    return watermark_enabled_;
}

// 加载水印图片
bool VideoRender::loadWatermarkImage(const char* watermark_path) {
    if (!watermark_path || strlen(watermark_path) == 0) {
        LOGE(TAG, "Invalid watermark path");
        return false;
    }
    
    std::string path(watermark_path);
    LOGI(TAG, "Loading watermark from: %s", path.c_str());
    
    // 先检查缓存中是否已有该图片
    watermark_cache_ = getImageFromCache(path);
    if (watermark_cache_) {
        LOGI(TAG, "Using cached watermark image: %dx%d", 
             watermark_cache_->width, watermark_cache_->height);
        return true;
    }
    
    // 缓存中没有，需要加载图片
    LOGI(TAG, "Loading new watermark image from file: %s", path.c_str());
    
    // 使用stb_image加载图片
    int width, height, channels;
    unsigned char* image_data = stbi_load(path.c_str(), &width, &height, &channels, 4); // 强制RGBA
    
    if (!image_data) {
        LOGE(TAG, "Failed to load watermark image: %s", stbi_failure_reason());
        return false;
    }
    
    LOGI(TAG, "Watermark image loaded successfully: %dx%d, %d channels", width, height, channels);
    
    // 创建缓存对象
    watermark_cache_ = std::make_shared<ImageCache>();
    watermark_cache_->data = image_data;
    watermark_cache_->width = width;
    watermark_cache_->height = height;
    watermark_cache_->channels = 4; // 强制RGBA
    watermark_cache_->path = path;
    
    // 添加到缓存
    addImageToCache(path, watermark_cache_);
    
    LOGI(TAG, "Watermark image cached: %dx%d", width, height);
    return true;
}

// 创建水印纹理
bool VideoRender::createWatermarkTexture() {
    if (!watermark_cache_ || !watermark_cache_->data) {
        LOGE(TAG, "No watermark data available");
        return false;
    }
    
    // 确保OpenGL上下文是活跃的
    if (egl_context_ == EGL_NO_CONTEXT || egl_display_ == EGL_NO_DISPLAY) {
        LOGE(TAG, "OpenGL context not available for watermark texture creation");
        return false;
    }
    
    // 确保当前上下文是活跃的
    if (!eglMakeCurrent(egl_display_, egl_surface_, egl_surface_, egl_context_)) {
        LOGE(TAG, "Failed to make OpenGL context current for watermark");
        return false;
    }
    
    LOGI(TAG, "Creating watermark texture with OpenGL context active");
    
    // 创建水印着色器程序
    watermark_vertex_shader_ = compileShader(GL_VERTEX_SHADER, watermark_vertex_shader_source_);
    if (watermark_vertex_shader_ == 0) {
        LOGE(TAG, "Failed to compile watermark vertex shader");
        return false;
    }
    
    watermark_fragment_shader_ = compileShader(GL_FRAGMENT_SHADER, watermark_fragment_shader_source_);
    if (watermark_fragment_shader_ == 0) {
        LOGE(TAG, "Failed to compile watermark fragment shader");
        return false;
    }
    
    watermark_shader_program_ = linkProgram(watermark_vertex_shader_, watermark_fragment_shader_);
    if (watermark_shader_program_ == 0) {
        LOGE(TAG, "Failed to link watermark shader program");
        return false;
    }
    
    // 获取着色器变量位置
    watermark_position_location_ = glGetAttribLocation(watermark_shader_program_, "a_position");
    watermark_texcoord_location_ = glGetAttribLocation(watermark_shader_program_, "a_texcoord");
    watermark_texture_location_ = glGetUniformLocation(watermark_shader_program_, "watermark_texture");
    watermark_alpha_location_ = glGetUniformLocation(watermark_shader_program_, "alpha");
    
    if (watermark_position_location_ == -1 || watermark_texcoord_location_ == -1 || 
        watermark_texture_location_ == -1 || watermark_alpha_location_ == -1) {
        LOGE(TAG, "Failed to get watermark shader variable locations");
        return false;
    }
    
    // 创建水印纹理
    glGenTextures(1, &watermark_texture_);
    glBindTexture(GL_TEXTURE_2D, watermark_texture_);
    
    // 设置纹理参数
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    
    // 上传纹理数据
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, watermark_cache_->width, watermark_cache_->height,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, watermark_cache_->data);
    
    if (!checkGLError("Create watermark texture")) {
        return false;
    }
    
    // 创建水印顶点数据
    float watermark_size = watermark_scale_ * 0.5f; // 缩放因子
    float watermark_x = (watermark_x_ - 0.5f) * 2.0f; // 转换到OpenGL坐标系
    float watermark_y = (0.5f - watermark_y_) * 2.0f; // 转换到OpenGL坐标系并翻转Y轴
    
    // 根据视频宽高比调整水印尺寸，保持正方形
    float video_aspect = (float)video_width_ / (float)video_height_ / 2.0f;
    float watermark_width = watermark_size;
    float watermark_height = watermark_size;
    
    if (video_aspect > 1.0f) {
        // 视频较宽，需要增大水印的高度来补偿拉伸
        watermark_height = watermark_size * video_aspect;
    } else {
        // 视频较高，需要增大水印的宽度来补偿压缩
        watermark_width = watermark_size * video_aspect;
    }
    
    const float watermark_vertices[] = {
        // 位置                                                                    纹理坐标
        watermark_x - watermark_width, watermark_y - watermark_height,  0.0f, 1.0f,  // 左下
        watermark_x + watermark_width, watermark_y - watermark_height,  1.0f, 1.0f,  // 右下
        watermark_x - watermark_width, watermark_y + watermark_height,  0.0f, 0.0f,  // 左上
        watermark_x + watermark_width, watermark_y + watermark_height,  1.0f, 0.0f   // 右上
    };
    
    // 创建水印顶点缓冲对象
    glGenBuffers(1, &watermark_vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, watermark_vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(watermark_vertices), watermark_vertices, GL_STATIC_DRAW);
    
    if (!checkGLError("Create watermark VBO")) {
        return false;
    }
    
    LOGI(TAG, "Watermark texture created successfully");
    return true;
}

// 渲染水印
bool VideoRender::renderWatermark() {
    if (!watermark_enabled_ || watermark_shader_program_ == 0 || watermark_texture_ == 0) {
        return false;
    }
    
    // 启用混合
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    // 使用水印着色器程序
    glUseProgram(watermark_shader_program_);
    
    // 绑定水印纹理
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, watermark_texture_);
    glUniform1i(watermark_texture_location_, 3);
    
    // 设置透明度
    glUniform1f(watermark_alpha_location_, watermark_alpha_);
    
    // 绑定顶点数据
    glBindBuffer(GL_ARRAY_BUFFER, watermark_vbo_);
    glVertexAttribPointer(watermark_position_location_, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(watermark_position_location_);
    
    glVertexAttribPointer(watermark_texcoord_location_, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), 
                         (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(watermark_texcoord_location_);
    
    // 绘制水印
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    
    // 禁用混合
    glDisable(GL_BLEND);
    
    return checkGLError("Render watermark");
}

// 清理水印资源
void VideoRender::cleanupWatermark() {
    if (watermark_texture_ != 0) {
        glDeleteTextures(1, &watermark_texture_);
        watermark_texture_ = 0;
    }
    
    if (watermark_vbo_ != 0) {
        glDeleteBuffers(1, &watermark_vbo_);
        watermark_vbo_ = 0;
    }
    
    if (watermark_shader_program_ != 0) {
        glDeleteProgram(watermark_shader_program_);
        watermark_shader_program_ = 0;
    }
    
    if (watermark_vertex_shader_ != 0) {
        glDeleteShader(watermark_vertex_shader_);
        watermark_vertex_shader_ = 0;
    }
    
    if (watermark_fragment_shader_ != 0) {
        glDeleteShader(watermark_fragment_shader_);
        watermark_fragment_shader_ = 0;
    }
    
    // 清理水印缓存引用
    watermark_cache_.reset();
    watermark_path_.clear();
    
    LOGI(TAG, "Watermark resources cleaned up");
}

// 播放速度控制方法实现

// 设置播放速度
void VideoRender::setPlaybackSpeed(float speed) {
    if (speed < 0.25f || speed > 4.0f) {
        LOGW(TAG, "Invalid playback speed: %.2f, clamping to valid range", speed);
        speed = std::max(0.25f, std::min(4.0f, speed));
    }
    
    LOGI(TAG, "Setting video playback speed to: %.2fx", speed);
    playback_speed_ = speed;
    
    // 基于原始帧间时长重新计算当前帧间时长
    double adjusted_frame_duration = base_frame_duration_ms_ / speed;
    frame_duration_ms_ = adjusted_frame_duration;
    
    LOGI(TAG, "Adjusted frame duration from base %.2fms to %.2fms (speed: %.2fx)", 
         base_frame_duration_ms_, frame_duration_ms_, speed);
}

// 获取播放速度
float VideoRender::getPlaybackSpeed() const {
    return playback_speed_.load();
}





