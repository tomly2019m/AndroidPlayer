//
// Created by 唐良平 on 7/11/2025.
//

#ifndef CIRCULAR_BUFFER_H
#define CIRCULAR_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <condition_variable>
#include <memory>

/**
 * 线程安全的环形缓冲区，专门用于音频PCM数据处理
 * 支持任意大小的数据存入和取出
 */
class CircularBuffer {
public:
    /**
     * 构造函数
     * @param capacity 缓冲区容量（字节）
     */
    explicit CircularBuffer(size_t capacity);
    
    /**
     * 析构函数
     */
    ~CircularBuffer();
    
    // 禁止拷贝和赋值
    CircularBuffer(const CircularBuffer&) = delete;
    CircularBuffer& operator=(const CircularBuffer&) = delete;
    
    /**
     * 写入数据到缓冲区
     * @param data 要写入的数据
     * @param size 数据大小（字节）
     * @return 实际写入的字节数
     */
    size_t write(const void* data, size_t size);
    
    /**
     * 非阻塞写入数据
     * @param data 要写入的数据
     * @param size 数据大小（字节）
     * @return 实际写入的字节数
     */
    size_t tryWrite(const void* data, size_t size);
    
    /**
     * 从缓冲区读取数据
     * @param data 读取数据的缓冲区
     * @param size 要读取的字节数
     * @return 实际读取的字节数
     */
    size_t read(void* data, size_t size);
    
    /**
     * 非阻塞读取数据
     * @param data 读取数据的缓冲区
     * @param size 要读取的字节数
     * @return 实际读取的字节数
     */
    size_t tryRead(void* data, size_t size);
    
    /**
     * 获取可用于读取的字节数
     * @return 可读取的字节数
     */
    size_t availableRead() const;
    
    /**
     * 获取可用于写入的字节数
     * @return 可写入的字节数
     */
    size_t availableWrite() const;
    
    /**
     * 清空缓冲区
     */
    void clear();
    
    /**
     * 检查缓冲区是否为空
     * @return true 如果为空
     */
    bool empty() const;
    
    /**
     * 检查缓冲区是否已满
     * @return true 如果已满
     */
    bool full() const;
    
    /**
     * 获取缓冲区容量
     * @return 缓冲区总容量（字节）
     */
    size_t capacity() const;
    
    /**
     * 获取当前数据大小
     * @return 当前存储的数据量（字节）
     */
    size_t size() const;

private:
    // 内部写入实现
    size_t writeInternal(const void* data, size_t size);
    
    // 内部读取实现
    size_t readInternal(void* data, size_t size);
    
    // 获取连续可写空间大小
    size_t getContiguousWriteSpace() const;
    
    // 获取连续可读数据大小
    size_t getContiguousReadSpace() const;

private:
    std::unique_ptr<uint8_t[]> buffer_;    // 缓冲区内存
    size_t capacity_;                       // 缓冲区容量
    size_t write_pos_;                      // 写入位置
    size_t read_pos_;                       // 读取位置
    size_t data_size_;                      // 当前数据大小
    
    mutable std::mutex mutex_;              // 互斥锁
    std::condition_variable not_empty_;     // 非空条件变量
    std::condition_variable not_full_;      // 非满条件变量
};

#endif // CIRCULAR_BUFFER_H 