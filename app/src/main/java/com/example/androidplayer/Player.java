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
        nativePlay(fileUri, mSurface);
        mState = PlayerState.Playing;
        duration = nativeGetDuration();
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
        nativeStop();
        mState = PlayerState.End;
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
    public double getProgress() {
//        Log.i("getProgress", nativeGetPosition() + " " + duration);
        return nativeGetPosition() / duration;
    }
    public PlayerState getState() {
        return mState;
    }
    public void setSpeed(float speed) {
        nativeSetSpeed(speed);
    }
    private native int nativePlay(String file, Surface surface);
    private native void nativePause(boolean p);
    private native int nativeSeek(double position);
    private native int nativeStop();
    private native int nativeSetSpeed(float speed);
    private native double nativeGetPosition();
    private native double nativeGetDuration();

    // 测试线程安全队列
    //public native void test();
}
