package com.example.androidplayer;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Surface;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * 视频预览器类
 * 负责管理视频缩略图的生成、缓存和显示
 */
public class Previewer {
    private static final String TAG = "Previewer";
    private static final String CACHE_DIR_NAME = "cache";
    private static final String INDEX_FILE_NAME = "index.json";
    private static final String THUMBNAIL_PREFIX = "thumb_";
    private static final String THUMBNAIL_SUFFIX = ".jpg";
    private static final int THUMBNAIL_INTERVAL_MS = 1000; // 每1秒生成一个缩略图
    
    private Context context;
    private String videoPath;
    private File cacheDir;
    private File indexFile;
    private List<ThumbnailIndex> thumbnailIndexes;
    private Surface previewSurface;
    private Handler mainHandler;
    
    // 缩略图索引项
    public static class ThumbnailIndex {
        public double timeStamp; // 时间戳（秒）
        public String fileName;  // 缩略图文件名
        
        public ThumbnailIndex(double timeStamp, String fileName) {
            this.timeStamp = timeStamp;
            this.fileName = fileName;
        }
    }
    
    public Previewer(Context context) {
        this.context = context;
        this.thumbnailIndexes = new ArrayList<>();
        this.mainHandler = new Handler(Looper.getMainLooper());
    }
    
    /**
     * 设置视频路径并初始化缓存
     */
    public boolean setVideoPath(String videoPath) {
        this.videoPath = videoPath;
        
        if (videoPath == null || videoPath.isEmpty()) {
            Log.e(TAG, "Video path is null or empty");
            return false;
        }
        
        // 获取视频文件所在目录
        File videoFile = new File(videoPath.replace("file:", ""));
        if (!videoFile.exists()) {
            Log.e(TAG, "Video file does not exist: " + videoPath);
            return false;
        }
        
        File videoDir = videoFile.getParentFile();
        if (videoDir == null) {
            Log.e(TAG, "Cannot get video directory");
            return false;
        }
        
        // 创建缓存目录
        cacheDir = new File(videoDir, CACHE_DIR_NAME);
        indexFile = new File(cacheDir, INDEX_FILE_NAME);
        
        Log.i(TAG, "Cache directory: " + cacheDir.getAbsolutePath());
        
        return initializeCache();
    }
    
    /**
     * 设置预览Surface
     */
    public void setPreviewSurface(Surface surface) {
        this.previewSurface = surface;
    }
    
    /**
     * 初始化缓存系统
     */
    private boolean initializeCache() {
        try {
            // 检查缓存目录是否存在
            if (cacheDir.exists()) {
                Log.i(TAG, "Cache directory exists, loading existing thumbnails");
                return loadExistingCache();
            } else {
                Log.i(TAG, "Cache directory does not exist, will create when generating thumbnails");
                // 创建缓存目录
                if (!cacheDir.mkdirs()) {
                    Log.e(TAG, "Failed to create cache directory");
                    return false;
                }
                return true;
            }
        } catch (Exception e) {
            Log.e(TAG, "Error initializing cache: " + e.getMessage());
            return false;
        }
    }
    
    /**
     * 加载现有的缓存和索引
     */
    private boolean loadExistingCache() {
        try {
            // 检查索引文件是否存在
            if (!indexFile.exists()) {
                Log.w(TAG, "Index file does not exist, cache directory might be incomplete");
                return true; // 返回true，允许重新生成
            }
            
            // 读取索引文件
            String indexContent = readFileContent(indexFile);
            if (indexContent == null || indexContent.isEmpty()) {
                Log.w(TAG, "Index file is empty or unreadable");
                return true;
            }
            
            // 解析JSON索引
            JSONObject indexJson = new JSONObject(indexContent);
            JSONArray thumbnailArray = indexJson.getJSONArray("thumbnails");
            
            thumbnailIndexes.clear();
            for (int i = 0; i < thumbnailArray.length(); i++) {
                JSONObject thumbObj = thumbnailArray.getJSONObject(i);
                double timeStamp = thumbObj.getDouble("timestamp");
                String fileName = thumbObj.getString("filename");
                
                // 检查缩略图文件是否存在
                File thumbFile = new File(cacheDir, fileName);
                if (thumbFile.exists()) {
                    thumbnailIndexes.add(new ThumbnailIndex(timeStamp, fileName));
                } else {
                    Log.w(TAG, "Thumbnail file missing: " + fileName);
                }
            }
            
            // 按时间戳排序
            Collections.sort(thumbnailIndexes, (a, b) -> Double.compare(a.timeStamp, b.timeStamp));
            
            Log.i(TAG, "Loaded " + thumbnailIndexes.size() + " thumbnail indexes");
            return true;
            
        } catch (JSONException | IOException e) {
            Log.e(TAG, "Error loading existing cache: " + e.getMessage());
            return true; // 返回true，允许重新生成
        }
    }
    
    /**
     * 开始生成缩略图缓存
     */
    public void startCacheGeneration(double videoDuration) {
        if (cacheDir == null) {
            Log.e(TAG, "Cache directory not initialized");
            return;
        }
        
        // 如果缓存已存在且完整，不需要重新生成
        if (isCacheComplete(videoDuration)) {
            Log.i(TAG, "Cache is complete, no need to regenerate");
            return;
        }
        
        Log.i(TAG, "Starting thumbnail cache generation for duration: " + videoDuration + " seconds");
        
        // 在后台线程生成缩略图
        Thread cacheThread = new Thread(() -> {
            generateThumbnailCache(videoDuration);
        });
        cacheThread.start();
    }
    
    /**
     * 检查缓存是否完整
     */
    private boolean isCacheComplete(double videoDuration) {
        if (thumbnailIndexes.isEmpty()) {
            return false;
        }
        
        // 计算预期的缩略图数量
        int expectedCount = (int) Math.ceil(videoDuration);
        
        // 检查数量是否匹配（允许一定的误差）
        return Math.abs(thumbnailIndexes.size() - expectedCount) <= 2;
    }
    
    /**
     * 生成缩略图缓存
     */
    private void generateThumbnailCache(double videoDuration) {
        try {
            Log.i(TAG, "Generating thumbnail cache...");
            
            // 清空现有索引
            thumbnailIndexes.clear();
            
            // 每1秒生成一个缩略图
            for (double timeStamp = 0; timeStamp < videoDuration; timeStamp += 1.0) {
                String fileName = THUMBNAIL_PREFIX + String.format("%.0f", timeStamp) + THUMBNAIL_SUFFIX;
                File thumbFile = new File(cacheDir, fileName);
                
                // 调用native方法生成缩略图
                if (generateThumbnailAt(videoPath, timeStamp, thumbFile.getAbsolutePath())) {
                    thumbnailIndexes.add(new ThumbnailIndex(timeStamp, fileName));
                    Log.d(TAG, "Generated thumbnail at " + timeStamp + "s: " + fileName);
                } else {
                    Log.w(TAG, "Failed to generate thumbnail at " + timeStamp + "s");
                }
                
                // 添加短暂延迟，避免CPU过载
                try {
                    Thread.sleep(100);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            
            // 保存索引文件
            saveIndexFile();
            
            Log.i(TAG, "Thumbnail cache generation completed. Generated " + thumbnailIndexes.size() + " thumbnails");
            
        } catch (Exception e) {
            Log.e(TAG, "Error generating thumbnail cache: " + e.getMessage());
        }
    }
    
    /**
     * 保存索引文件
     */
    private void saveIndexFile() {
        try {
            JSONObject indexJson = new JSONObject();
            JSONArray thumbnailArray = new JSONArray();
            
            for (ThumbnailIndex index : thumbnailIndexes) {
                JSONObject thumbObj = new JSONObject();
                thumbObj.put("timestamp", index.timeStamp);
                thumbObj.put("filename", index.fileName);
                thumbnailArray.put(thumbObj);
            }
            
            indexJson.put("thumbnails", thumbnailArray);
            indexJson.put("video_path", videoPath);
            indexJson.put("generated_time", System.currentTimeMillis());
            
            // 写入文件
            writeFileContent(indexFile, indexJson.toString());
            
            Log.i(TAG, "Index file saved: " + indexFile.getAbsolutePath());
            
        } catch (JSONException | IOException e) {
            Log.e(TAG, "Error saving index file: " + e.getMessage());
        }
    }
    
    /**
     * 根据进度显示预览
     */
    public void showPreviewAt(double progress) {
        if (thumbnailIndexes.isEmpty() || previewSurface == null) {
            Log.d(TAG, "No thumbnails available or preview surface not set");
            return;
        }
        
        // 找到最接近的缩略图
        ThumbnailIndex targetIndex = findClosestThumbnail(progress);
        if (targetIndex == null) {
            Log.d(TAG, "No suitable thumbnail found for progress: " + progress);
            return;
        }
        
        // 在主线程中加载和显示缩略图
        mainHandler.post(() -> {
            displayThumbnail(targetIndex);
        });
    }
    
    /**
     * 找到最接近指定进度的缩略图
     */
    private ThumbnailIndex findClosestThumbnail(double progress) {
        if (thumbnailIndexes.isEmpty()) {
            return null;
        }
        
        ThumbnailIndex closest = thumbnailIndexes.get(0);
        double minDiff = Math.abs(closest.timeStamp - progress);
        
        for (ThumbnailIndex index : thumbnailIndexes) {
            double diff = Math.abs(index.timeStamp - progress);
            if (diff < minDiff) {
                minDiff = diff;
                closest = index;
            }
        }
        
        return closest;
    }
    
    /**
     * 显示缩略图
     */
    private void displayThumbnail(ThumbnailIndex index) {
        try {
            File thumbFile = new File(cacheDir, index.fileName);
            if (!thumbFile.exists()) {
                Log.w(TAG, "Thumbnail file does not exist: " + index.fileName);
                return;
            }
            
            // 加载位图
            Bitmap bitmap = BitmapFactory.decodeFile(thumbFile.getAbsolutePath());
            if (bitmap == null) {
                Log.w(TAG, "Failed to decode thumbnail: " + index.fileName);
                return;
            }
            
            // 渲染到Surface（这里需要实现Surface渲染逻辑）
            renderBitmapToSurface(bitmap);
            
            Log.d(TAG, "Displayed thumbnail: " + index.fileName + " at " + index.timeStamp + "s");
            
        } catch (Exception e) {
            Log.e(TAG, "Error displaying thumbnail: " + e.getMessage());
        }
    }
    
    /**
     * 将位图渲染到Surface
     */
    private void renderBitmapToSurface(Bitmap bitmap) {
        if (previewSurface == null) {
            Log.w(TAG, "Preview surface is null, cannot render bitmap");
            return;
        }
        
        try {
            // 获取Surface的Canvas来绘制bitmap
            Canvas canvas = previewSurface.lockCanvas(null);
            if (canvas != null) {
                // 清除画布
                canvas.drawColor(Color.BLACK);
                
                // 计算缩放和居中显示
                float canvasWidth = canvas.getWidth();
                float canvasHeight = canvas.getHeight();
                float bitmapWidth = bitmap.getWidth();
                float bitmapHeight = bitmap.getHeight();
                
                // 计算缩放比例，保持宽高比
                float scaleX = canvasWidth / bitmapWidth;
                float scaleY = canvasHeight / bitmapHeight;
                float scale = Math.min(scaleX, scaleY);
                
                // 计算居中位置
                float scaledWidth = bitmapWidth * scale;
                float scaledHeight = bitmapHeight * scale;
                float left = (canvasWidth - scaledWidth) / 2;
                float top = (canvasHeight - scaledHeight) / 2;
                
                // 创建目标矩形
                RectF destRect = new RectF(left, top, left + scaledWidth, top + scaledHeight);
                
                // 绘制bitmap
                canvas.drawBitmap(bitmap, null, destRect, null);
                
                // 释放Canvas
                previewSurface.unlockCanvasAndPost(canvas);
                
                Log.d(TAG, "Bitmap rendered to surface successfully");
            } else {
                Log.w(TAG, "Failed to lock canvas for surface rendering");
            }
        } catch (Exception e) {
            Log.e(TAG, "Error rendering bitmap to surface: " + e.getMessage());
        }
    }
    
    /**
     * 清理资源
     */
    public void cleanup() {
        thumbnailIndexes.clear();
        previewSurface = null;
    }
    
    // 工具方法
    private String readFileContent(File file) throws IOException {
        StringBuilder content = new StringBuilder();
        try (InputStream is = new FileInputStream(file)) {
            byte[] buffer = new byte[1024];
            int length;
            while ((length = is.read(buffer)) != -1) {
                content.append(new String(buffer, 0, length, StandardCharsets.UTF_8));
            }
        }
        return content.toString();
    }
    
    private void writeFileContent(File file, String content) throws IOException {
        try (FileOutputStream fos = new FileOutputStream(file)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
            fos.flush();
        }
    }
    
    // Native方法声明
    private native boolean generateThumbnailAt(String videoPath, double timeStamp, String outputPath);
} 