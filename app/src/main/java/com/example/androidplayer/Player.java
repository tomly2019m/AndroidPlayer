package com.example.androidplayer;
import android.util.Log;
import android.view.Surface;

import androidx.core.util.Pair;

import java.math.BigDecimal;

public class Player {
    private long nativeContext;
    public enum PlayerState {
        None,
        Playing,
        Paused,
        End,
        Seeking
    }
    private Surface mSurface;
    private PlayerState mState = PlayerState.None;
    private String fileUri;
    private double duration;
    public void setDataSource(String uri) {
        fileUri = uri;
    }
    public void setSurface(Surface surface) {
        mSurface = surface;
    }
    public void start() {
        Log.i("Player", "Starting playback: " + fileUri);
        
        // 确保每次都重新从头开始播放
        nativePlay(fileUri, mSurface);
        mState = PlayerState.Playing;
        duration = nativeGetDuration();
        
        Log.i("Player", "Playback started, duration: " + duration + " seconds");
    }
    public void pause(boolean p) {
        nativePause(p);
        if (p) {
            mState = PlayerState.Paused;
        } else {
            mState = PlayerState.Playing;
        }
    }
    public void stop() {
        Log.i("Player", "Stopping playback");
        nativeStop();
        mState = PlayerState.End;
        Log.i("Player", "Playback stopped, state: " + mState);
    }
    public void seek(double position) {
        // 设置Seeking状态
        PlayerState originalState = mState;
        mState = PlayerState.Seeking;
        
        int result = nativeSeek(position);
        
        if (result == 0) {
            // Seek成功，恢复原状态（除非原来是End状态）
            if (originalState != PlayerState.End) {
                mState = originalState;
            } else {
                mState = PlayerState.Paused; // Seek后暂停
            }
        } else {
            // Seek失败，恢复原状态
            mState = originalState;
            throw new RuntimeException("Seek failed with error code: " + result);
        }
    }
    public void seekPreview(double position) {
        // 设置Seeking状态
        PlayerState originalState = mState;
        mState = PlayerState.Seeking;

        int result = nativeSeekPreview(position);

        if (result == 0) {
            // Seek成功，恢复原状态（除非原来是End状态）
            if (originalState != PlayerState.End) {
                mState = originalState;
            } else {
                mState = PlayerState.Paused; // Seek后暂停
            }
        } else {
            // Seek失败，恢复原状态
            mState = originalState;
            throw new RuntimeException("Seek failed with error code: " + result);
        }
    }
    public double getProgress() {
        // 如果播放器已停止，直接返回0
        if (mState == PlayerState.End || mState == PlayerState.None) {
            return 0.0;
        }
        
        // 避免除以0的情况
        if (duration <= 0) {
            return 0.0;
        }
        
        double progress = nativeGetPosition() / duration;
        return Math.max(0.0, Math.min(1.0, progress)); // 确保进度在0-1之间
    }
    public PlayerState getState() {
        return mState;
    }
    
    public double getDuration() {
        return duration;
    }
    /**
     * 设置播放速度
     * @param speed 播放速度 (0.25-4.0)
     * @return 0表示成功，负数表示失败
     */
    public int setSpeed(float speed) {
        Log.i("Player", "Setting playback speed to: " + speed + "x");
        return nativeSetSpeed(speed);
    }
    
    /**
     * 设置水印
     * @param watermarkPath 水印图片路径
     * @param x 水印X坐标（0.0-1.0，相对于视频宽度的比例）
     * @param y 水印Y坐标（0.0-1.0，相对于视频高度的比例）
     * @param scale 水印缩放比例（0.0-1.0）
     * @param alpha 水印透明度（0.0-1.0）
     * @return 0表示成功，负数表示失败
     */
    public int setWatermark(String watermarkPath, float x, float y, float scale, float alpha) {
        Log.i("Player", "Setting watermark: " + watermarkPath + 
              ", pos=(" + x + "," + y + "), scale=" + scale + ", alpha=" + alpha);
        return nativeSetWatermark(watermarkPath, x, y, scale, alpha);
    }
    
    /**
     * 设置水印（使用默认参数）
     * @param watermarkPath 水印图片路径
     * @return 0表示成功，负数表示失败
     */
    public int setWatermark(String watermarkPath) {
        return setWatermark(watermarkPath, 0.8f, 0.8f, 0.2f, 0.8f);
    }
    
    /**
     * 清除水印
     * @return 0表示成功，负数表示失败
     */
    public int clearWatermark() {
        Log.i("Player", "Clearing watermark");
        return nativeClearWatermark();
    }
    
    private native int nativePlay(String file, Surface surface);
    private native void nativePause(boolean p);
    private native int nativeSeek(double position);
    private native int nativeSeekPreview(double position);
    private native int nativeStop();
    private native int nativeSetSpeed(float speed);
    private native double nativeGetPosition();
    private native double nativeGetDuration();
    private native int nativeSetWatermark(String watermarkPath, float x, float y, float scale, float alpha);
    private native int nativeClearWatermark();

    // 测试线程安全队列
    //public native void test();
}
