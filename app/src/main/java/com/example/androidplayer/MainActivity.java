package com.example.androidplayer;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AlertDialog;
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
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import com.example.androidplayer.databinding.ActivityMainBinding;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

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
    private volatile boolean shouldUpdateProgress = true;  // 控制是否应该更新进度条
    private int lastSeekProgress = -1;  // 记录最后一次用户拖拽的位置
    private float currentPlaybackSpeed = 1.0f;  // 当前播放速度
    
    // 预览相关
    private Previewer previewer;
    private FrameLayout previewContainer;
    private SurfaceView previewSurface;
    private TextView previewTimeText;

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
                if (msg.what == 1 && shouldUpdateProgress && !isUserSeeking) {
                    Bundle bundle = msg.getData();
                    int progress = bundle.getInt("progress");
                    // 双重检查，确保用户没有在拖拽时更新进度条
                    if (!isUserSeeking && shouldUpdateProgress) {
                        mSeekBar.setProgress(progress);
                    }
                }
            }
        };

        player = new Player();
        
        // 初始化预览器
        previewer = new Previewer(this);
        previewContainer = findViewById(R.id.previewContainer);
        previewSurface = findViewById(R.id.previewSurface);
        previewTimeText = findViewById(R.id.previewTime);

        // 校验文件 是否可用
        //validFileExist("/sdcard/test-tlp.mp4");
        //player.test();

        player.setDataSource("file:/sdcard/857852097_nb3-1-16.mp4");
        player.setDataSource("file:/sdcard/test-tlp.mp4");
        
        // 设置预览器的视频路径（使用最后设置的数据源）
        String currentVideoPath = "file:/sdcard/test-tlp.mp4";
        if (previewer.setVideoPath(currentVideoPath)) {
            Log.i(TAG, "Previewer initialized with video: " + currentVideoPath);
        } else {
            Log.w(TAG, "Failed to initialize previewer with video: " + currentVideoPath);
        }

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
        
        // 设置预览Surface回调
        previewSurface.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(@NonNull SurfaceHolder holder) {
                previewer.setPreviewSurface(holder.getSurface());
                Log.i(TAG, "Preview surface created and set to previewer");
            }

            @Override
            public void surfaceChanged(@NonNull SurfaceHolder holder, int format, int width, int height) {
                Log.i(TAG, "Preview surface changed: " + width + "x" + height);
            }

            @Override
            public void surfaceDestroyed(@NonNull SurfaceHolder holder) {
                Log.i(TAG, "Preview surface destroyed");
            }
        });

        Thread progressThread = new Thread(() -> {
            int progress;
            while (true) {
                try {
                    progress = (int) Math.round(player.getProgress() * 100);
                    
                    // 多重检查：用户没有拖动 AND 应该更新进度 AND 播放器状态正常
                    if (!isUserSeeking && shouldUpdateProgress && 
                        (player.getState() == Player.PlayerState.Playing || 
                         player.getState() == Player.PlayerState.Paused)) {
                        setSeekBar(progress);
                    }
                    
                    Thread.sleep(200); // 减少更新间隔，提供更流畅的体验
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                } catch (Exception e) {
                    Log.e(TAG, "Error in progress thread: " + e.getMessage());
                    try {
                        Thread.sleep(500);
                    } catch (InterruptedException ie) {
                        Thread.currentThread().interrupt();
                        break;
                    }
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
                    
                    // 启动缩略图缓存生成
                    double videoDuration = player.getDuration();
                    if (videoDuration > 0) {
                        previewer.startCacheGeneration(videoDuration);
                        Log.i(TAG, "Started thumbnail cache generation for duration: " + videoDuration + "s");
                    }
                    
                    // 恢复播放速度（如果不是默认速度）
                    if (currentPlaybackSpeed != 1.0f) {
                        try {
                            int result = player.setSpeed(currentPlaybackSpeed);
                            if (result == 0) {
                                Log.i(TAG, "Restored playback speed to: " + currentPlaybackSpeed + "x");
                                // 更新速度按钮显示
                                Button speedButton = findViewById(R.id.button3);
                                speedButton.setText(formatSpeedText(currentPlaybackSpeed));
                            } else {
                                Log.e(TAG, "Failed to restore playback speed: " + result);
                            }
                        } catch (Exception e) {
                            Log.e(TAG, "Exception restoring speed: " + e.getMessage());
                        }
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
            
            // 先停止进度更新
            shouldUpdateProgress = false;
            isUserSeeking = false;

            // 清除Handler中的所有消息
            mHandler.removeCallbacksAndMessages(null);
            
            // 停止播放器
            player.stop();
            play.setText("播放");
            
            // 重置进度条
            mSeekBar.setProgress(0);
            
            // 重置所有状态
            lastSeekProgress = -1;
            shouldUpdateProgress = true;
            
            Log.i(TAG, "Player stopped, state: " + player.getState());
        });

        Button speed = findViewById(R.id.button3);
        speed.setText("1x");
        speed.setOnClickListener(v -> {
            Log.i(TAG, "Speed button clicked");
            showSpeedSelector();
        });

        // 水印按钮
        Button setWatermark = findViewById(R.id.btnSetWatermark);
        setWatermark.setOnClickListener(v -> {
            Log.i(TAG, "Set watermark button clicked");
            // 使用实际的图片文件路径
            String watermarkPath = "/sdcard/fingerprint.png";
            
            // 设置水印在右下角，缩放为20%，透明度80%
            int result = player.setWatermark(watermarkPath, 0.8f, 0.8f, 0.5f, 0.3f);
            
            if (result == 0) {
                Log.i(TAG, "Watermark set successfully");
                // 可以在这里添加Toast提示
            } else {
                Log.e(TAG, "Failed to set watermark, error code: " + result);
                // 可以在这里添加错误提示
            }
        });

        Button clearWatermark = findViewById(R.id.btnClearWatermark);
        clearWatermark.setOnClickListener(v -> {
            Log.i(TAG, "Clear watermark button clicked");
            int result = player.clearWatermark();
            
            if (result == 0) {
                Log.i(TAG, "Watermark cleared successfully");
                Toast.makeText(this, "水印已清除", Toast.LENGTH_SHORT).show();
            } else {
                Log.e(TAG, "Failed to clear watermark, error code: " + result);
                Toast.makeText(this, "清除水印失败", Toast.LENGTH_SHORT).show();
            }
        });

        // 选择视频按钮
        Button selectVideo = findViewById(R.id.btnSelectVideo);
        selectVideo.setOnClickListener(v -> {
            Log.i(TAG, "Select video button clicked");
            showVideoSelector();
        });

        mSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (fromUser) {
                    // 用户拖动时记录位置，用于显示预览
                    lastSeekProgress = progress;
                    Log.i("onProgressChanged", "User dragging to: " + progress + "%");
                    
                    // 显示预览
                    double videoDuration = player.getDuration();
                    if (videoDuration > 0) {
                        double targetTime = (progress / 100.0) * videoDuration;
                        previewer.showPreviewAt(targetTime);
                        
                        // 更新预览时间显示
                        int minutes = (int) (targetTime / 60);
                        int seconds = (int) (targetTime % 60);
                        String timeText = String.format("%02d:%02d", minutes, seconds);
                        previewTimeText.setText(timeText);
                        
                        Log.d(TAG, "Showing preview at " + targetTime + "s (" + timeText + ")");
                    }
                    
                    player.seekPreview((double) progress / 100.0);
                }
            }
            
            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
                Log.i("SeekBar", "User started dragging");
                // 立即停止进度更新
                isUserSeeking = true;
                shouldUpdateProgress = false;
                
                // 清除Handler中待处理的进度更新消息
                mHandler.removeMessages(1);
                
                // 记录开始拖拽的位置
                lastSeekProgress = seekBar.getProgress();
                
                // 显示预览容器
                previewContainer.setVisibility(View.VISIBLE);
                Log.i(TAG, "Preview container shown");
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                final int finalProgress = seekBar.getProgress();
                Log.i("SeekBar", "User stopped dragging, seeking to: " + finalProgress + "%");
                
                // 隐藏预览容器
                previewContainer.setVisibility(View.GONE);
                Log.i(TAG, "Preview container hidden");
                
                try {
                    // 执行seek操作
                    player.seek((double) finalProgress / 100);
                    
                    // 短暂延迟后恢复进度更新，给seek操作一些时间完成
                    mHandler.postDelayed(() -> {
                        isUserSeeking = false;
                        shouldUpdateProgress = true;
                        lastSeekProgress = -1;
                        Log.i("SeekBar", "Progress updates resumed after seek");
                    }, 300); // 300ms延迟
                    
                } catch (Exception e) {
                    Log.e("SeekBar", "Seek operation failed: " + e.getMessage());
                    // 即使seek失败也要恢复进度更新
                    isUserSeeking = false;
                    shouldUpdateProgress = true;
                    lastSeekProgress = -1;
                }
            }
        });
    }
    
    @Override
    protected void onDestroy() {
        super.onDestroy();
        
        // 清理预览器资源
        if (previewer != null) {
            previewer.cleanup();
            Log.i(TAG, "Previewer cleaned up");
        }
    }

    private void setSeekBar(int progress) {
        // 只有在应该更新进度且用户没有拖拽时才发送消息
        if (shouldUpdateProgress && !isUserSeeking) {
            Bundle bundle = new Bundle();
            bundle.putInt("progress", progress);
            Message msg = new Message();
            msg.setData(bundle);
            msg.what = 1;
            mHandler.sendMessage(msg);
        }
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

    // 显示视频选择器
    private void showVideoSelector() {
        // 扫描sdcard目录下的视频文件
        List<File> videoFiles = scanVideoFiles();
        
        if (videoFiles.isEmpty()) {
            Toast.makeText(this, "未找到视频文件", Toast.LENGTH_SHORT).show();
            return;
        }
        
        // 创建文件名数组用于对话框显示
        String[] fileNames = new String[videoFiles.size()];
        for (int i = 0; i < videoFiles.size(); i++) {
            File file = videoFiles.get(i);
            // 显示文件名和大小
            double sizeMB = file.length() / 1024.0 / 1024.0;
            fileNames[i] = file.getName() + " (" + String.format("%.1f MB", sizeMB) + ")";
        }
        
        // 创建选择对话框
        AlertDialog.Builder builder = new AlertDialog.Builder(this);
        builder.setTitle("选择视频文件")
               .setItems(fileNames, (dialog, which) -> {
                   File selectedFile = videoFiles.get(which);
                   Log.i(TAG, "Selected video: " + selectedFile.getAbsolutePath());
                   
                   // 停止当前播放
                   player.stop();
                   ((Button) findViewById(R.id.button)).setText("播放");
                   ((SeekBar) findViewById(R.id.seekBar)).setProgress(0);
                   
                   // 设置新的视频源
                   String videoPath = "file:" + selectedFile.getAbsolutePath();
                   player.setDataSource(videoPath);
                   
                   // 更新预览器的视频路径
                   if (previewer.setVideoPath(videoPath)) {
                       Log.i(TAG, "Previewer updated with new video: " + videoPath);
                   } else {
                       Log.w(TAG, "Failed to update previewer with new video: " + videoPath);
                   }
                   
                   Toast.makeText(this, "已选择: " + selectedFile.getName(), Toast.LENGTH_SHORT).show();
               })
                               .setNegativeButton("取消", null)
                .show();
     }
     
     // 格式化播放速度文本
     private String formatSpeedText(float speed) {
         if (speed == 0.25f) return "0.25x";
         if (speed == 0.5f) return "0.5x";
         if (speed == 0.75f) return "0.75x";
         if (speed == 1.0f) return "1x";
         if (speed == 1.25f) return "1.25x";
         if (speed == 1.5f) return "1.5x";
         if (speed == 2.0f) return "2x";
         if (speed == 3.0f) return "3x";
         if (speed == 4.0f) return "4x";
         return String.format("%.2fx", speed);
     }
    
    // 扫描sdcard目录下的视频文件
    private List<File> scanVideoFiles() {
        List<File> videoFiles = new ArrayList<>();
        File sdcardDir = new File("/sdcard/");
        
        if (!sdcardDir.exists() || !sdcardDir.isDirectory()) {
            Log.e(TAG, "sdcard directory not accessible");
            return videoFiles;
        }
        
        try {
            scanVideoFilesRecursive(sdcardDir, videoFiles, 2); // 最多扫描2层深度
        } catch (Exception e) {
            Log.e(TAG, "Error scanning video files: " + e.getMessage());
        }
        
        Log.i(TAG, "Found " + videoFiles.size() + " video files");
        return videoFiles;
    }
    
    // 递归扫描视频文件
    private void scanVideoFilesRecursive(File dir, List<File> videoFiles, int maxDepth) {
        if (maxDepth <= 0) return;
        
        File[] files = dir.listFiles();
        if (files == null) return;
        
        for (File file : files) {
            if (file.isDirectory() && !file.getName().startsWith(".")) {
                // 递归扫描子目录，但跳过隐藏目录
                scanVideoFilesRecursive(file, videoFiles, maxDepth - 1);
            } else if (file.isFile() && isVideoFile(file)) {
                videoFiles.add(file);
            }
        }
    }
    
    // 判断是否为视频文件
    private boolean isVideoFile(File file) {
        String name = file.getName().toLowerCase();
        return name.endsWith(".mp4") || name.endsWith(".avi") || name.endsWith(".mkv") || 
               name.endsWith(".mov") || name.endsWith(".wmv") || name.endsWith(".flv") ||
               name.endsWith(".3gp") || name.endsWith(".webm");
    }
    
    // 显示倍速选择器
    private void showSpeedSelector() {
        // 倍速选项和对应的显示文本
        final float[] speedValues = {0.25f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 3.0f, 4.0f};
        final String[] speedTexts = {"0.25x", "0.5x", "0.75x", "1x", "1.25x", "1.5x", "2x", "3x", "4x"};
        
        // 获取当前速度（默认1.0x）
        Button speedButton = findViewById(R.id.button3);
        String currentSpeedText = speedButton.getText().toString();
        int currentSelection = 3; // 默认选择1x
        
        // 找到当前选中的速度
        for (int i = 0; i < speedTexts.length; i++) {
            if (speedTexts[i].equals(currentSpeedText)) {
                currentSelection = i;
                break;
            }
        }
        
        // 创建选择对话框
        AlertDialog.Builder builder = new AlertDialog.Builder(this);
        builder.setTitle("选择播放速度")
               .setSingleChoiceItems(speedTexts, currentSelection, (dialog, which) -> {
                   float selectedSpeed = speedValues[which];
                   String selectedText = speedTexts[which];
                   
                   Log.i(TAG, "Speed selected: " + selectedSpeed + "x");
                   
                                       // 调用native方法设置播放速度
                    try {
                        int result = player.setSpeed(selectedSpeed);
                        if (result == 0) {
                            // 设置成功，更新按钮文本和保存状态
                            speedButton.setText(selectedText);
                            currentPlaybackSpeed = selectedSpeed;  // 保存当前速度
                            Toast.makeText(this, "播放速度已设置为 " + selectedText, Toast.LENGTH_SHORT).show();
                            Log.i(TAG, "Speed set successfully to: " + selectedSpeed + "x");
                        } else {
                            // 设置失败
                            Toast.makeText(this, "设置播放速度失败", Toast.LENGTH_SHORT).show();
                            Log.e(TAG, "Failed to set speed: " + result);
                        }
                    } catch (Exception e) {
                        Log.e(TAG, "Exception setting speed: " + e.getMessage());
                        Toast.makeText(this, "设置播放速度时出错", Toast.LENGTH_SHORT).show();
                    }
                   
                   dialog.dismiss();
               })
               .setNegativeButton("取消", null)
               .show();
    }
}