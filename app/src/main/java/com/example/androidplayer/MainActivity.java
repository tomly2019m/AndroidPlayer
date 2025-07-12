package com.example.androidplayer;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;

import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.provider.Settings;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.SeekBar;

import com.example.androidplayer.databinding.ActivityMainBinding;

import java.io.File;

public class MainActivity extends AppCompatActivity {
    private static final String TAG = "AndroidPlayer";
    
    // Used to load the 'androidplayer' library on application startup.
    static {
        System.loadLibrary("androidplayer");
    }

    private Player player;
    private Handler mHandler;
    private SeekBar mSeekBar;
    private boolean isUserSeeking = false;  // 标记用户是否正在拖动SeekBar

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            if (!Environment.isExternalStorageManager()) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        }

        setContentView(ActivityMainBinding.inflate(getLayoutInflater()).getRoot());

        mSeekBar = findViewById(R.id.seekBar);

        mHandler = new Handler(Looper.getMainLooper()) {
            public void handleMessage(@NonNull Message msg) {
                super.handleMessage(msg);
                if (msg.what == 1) {
                    Bundle bundle = msg.getData();
                    int progress = bundle.getInt("progress");
                    mSeekBar.setProgress(progress);
                }
            }
        };

        player = new Player();

        // 校验文件 是否可用
        //validFileExist("/sdcard/test-tlp.mp4");
        //player.test();

        player.setDataSource("file:/sdcard/857852097_nb3-1-16.mp4");

        ((SurfaceView) findViewById(R.id.surfaceView)).getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(@NonNull SurfaceHolder holder) {
                player.setSurface(holder.getSurface());
            }

            @Override
            public void surfaceChanged(@NonNull SurfaceHolder holder, int format, int width, int height) {

            }

            @Override
            public void surfaceDestroyed(@NonNull SurfaceHolder holder) {

            }
        });

        Thread progressThread = new Thread(() -> {
            int progress;
            while (true) {
                progress = (int) Math.round(player.getProgress() * 100);
//                Log.i("progress", "current progress: " + progress);
                
                // 只有在用户没有拖动SeekBar时才更新进度
                if (!isUserSeeking) {
                    setSeekBar(progress);
                }
                
                try {
                    Thread.sleep(500);
                } catch (InterruptedException e) {
                    throw new RuntimeException(e);
                }
            }
        });
        Button play = findViewById(R.id.button);
        play.setText("播放");
        play.setOnClickListener(v -> {
            Log.i(TAG, "Play button clicked, current state: " + player.getState());
            switch (player.getState()) {
                case None:
                case End:
                    Log.i(TAG, "Starting playback from beginning");
                    player.start();
                    if (!progressThread.isAlive()) {
                        progressThread.start();
                        Log.i(TAG, "Progress thread started");
                    }
                    play.setText("暂停");
                    break;
                case Playing:
                    Log.i(TAG, "Pausing playback");
                    player.pause(true);
                    play.setText("播放");
                    break;
                case Paused:
                    Log.i(TAG, "Resuming playback");
                    player.pause(false);
                    play.setText("暂停");
                    break;
                case Seeking:
                    Log.i(TAG, "Player is seeking, ignoring play button");
                    break;
                default:
                    Log.w(TAG, "Unknown player state: " + player.getState());
                    break;
            }
        });

        Button stop = findViewById(R.id.button2);
        stop.setOnClickListener(v -> {
            Log.i(TAG, "Stop button clicked");
            player.stop();
            play.setText("播放");
            setSeekBar(0);
            
            // 重置用户拖动状态
            isUserSeeking = false;
            
            Log.i(TAG, "Player stopped, state: " + player.getState());
        });

        Button speed = findViewById(R.id.button3);
        speed.setText("1x");
        speed.setOnClickListener(v -> {
            switch (speed.getText().toString()) {
                case "2x":
                    player.setSpeed(3);
                    speed.setText("3x");
                    break;
                case "3x":
                    player.setSpeed(0.5f);
                    speed.setText("0.5x");
                    break;
                case "0.5x":
                    player.setSpeed(1);
                    speed.setText("1x");
                    break;
                case "1x":
                    player.setSpeed(2);
                    speed.setText("2x");
                    break;
            }
        });

        mSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (fromUser) {
                    // 用户拖动时只记录位置，不执行seek
                    Log.i("onProgressChanged", "User dragging to: " + progress + "%");
                    // 这里可以选择显示预览位置，但不实际跳转
                }
            }
            
            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
                Log.i("SeekBar", "User started dragging");
                isUserSeeking = true;
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                Log.i("SeekBar", "User stopped dragging, seeking to: " + seekBar.getProgress() + "%");
                isUserSeeking = false;
                // 只在用户放手时执行seek操作
                player.seek((double) seekBar.getProgress() / 100);
            }
        });
    }

    private void setSeekBar(int progress) {
        Bundle bundle = new Bundle();
        bundle.putInt("progress", progress);
        Message msg = new Message();
        msg.setData(bundle);
        msg.what = 1;
        mHandler.sendMessage(msg);
    }


    // 验证一下目标路径是否可读
    private static void validFileExist(String filePath) {

        Log.d(TAG, "开始检查视频文件...");
        Log.d(TAG, "文件路径: " + filePath);

        // 检查文件是否存在
        File videoFile = new File(filePath);
        if (videoFile.exists()) {
            Log.d(TAG, "✓ 文件存在");
            Log.d(TAG, "文件大小: " + videoFile.length() + " bytes (" + (videoFile.length() / 1024.0 / 1024.0) + " MB)");
            Log.d(TAG, "文件可读: " + videoFile.canRead());
            Log.d(TAG, "文件最后修改时间: " + new java.util.Date(videoFile.lastModified()));

            // 检查外部存储状态
            String externalStorageState = Environment.getExternalStorageState();
            Log.d(TAG, "外部存储状态: " + externalStorageState);

            if (Environment.MEDIA_MOUNTED.equals(externalStorageState)) {
                Log.d(TAG, "✓ 外部存储已挂载");
            } else {
                Log.e(TAG, "✗ 外部存储未正确挂载");
            }

        } else {
            Log.e(TAG, "✗ 文件不存在: " + filePath);

            // 尝试列出/sdcard/目录下的所有文件
            File sdcardDir = new File("/sdcard/");
            if (sdcardDir.exists() && sdcardDir.isDirectory()) {
                Log.d(TAG, "/sdcard/ 目录内容:");
                File[] files = sdcardDir.listFiles();
                if (files != null) {
                    for (File file : files) {
                        if (file.getName().contains("test") || file.getName().contains("mp4")) {
                            Log.d(TAG, "- " + file.getName() + " (大小: " + file.length() + " bytes)");
                        }
                    }
                } else {
                    Log.e(TAG, "无法读取/sdcard/目录内容");
                }
            }
        }
    }
}