//
// Created by 唐良平 on 7/11/2025.
//

#include "util/circular_buffer.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

CircularBuffer::CircularBuffer(size_t capacity) 
    : capacity_(capacity), write_pos_(0), read_pos_(0), data_size_(0) {
    if (capacity == 0) {
        throw std::invalid_argument("Buffer capacity cannot be zero");
    }
    buffer_ = std::make_unique<uint8_t[]>(capacity);
}

CircularBuffer::~CircularBuffer() = default;

size_t CircularBuffer::write(const void* data, size_t size) {
    std::unique_lock<std::mutex> lock(mutex_);
    
    // 等待直到有足够的空间或者能写入部分数据
    not_full_.wait(lock, [this]() { return data_size_ < capacity_; });
    
    return writeInternal(data, size);
}

size_t CircularBuffer::tryWrite(const void* data, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    return writeInternal(data, size);
}

size_t CircularBuffer::read(void* data, size_t size) {
    std::unique_lock<std::mutex> lock(mutex_);
    
    // 等待直到有数据可读
    not_empty_.wait(lock, [this]() { return data_size_ > 0; });
    
    return readInternal(data, size);
}

size_t CircularBuffer::tryRead(void* data, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    return readInternal(data, size);
}

size_t CircularBuffer::availableRead() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_size_;
}

size_t CircularBuffer::availableWrite() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return capacity_ - data_size_;
}

void CircularBuffer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    write_pos_ = 0;
    read_pos_ = 0;
    data_size_ = 0;
    not_full_.notify_all();
}

bool CircularBuffer::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_size_ == 0;
}

bool CircularBuffer::full() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_size_ == capacity_;
}

size_t CircularBuffer::capacity() const {
    return capacity_;
}

size_t CircularBuffer::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_size_;
}

size_t CircularBuffer::writeInternal(const void* data, size_t size) {
    if (size == 0 || data == nullptr) {
        return 0;
    }
    
    // 计算可写入的字节数
    size_t available_space = capacity_ - data_size_;
    size_t bytes_to_write = std::min(size, available_space);
    
    if (bytes_to_write == 0) {
        return 0;
    }
    
    const uint8_t* src = static_cast<const uint8_t*>(data);
    size_t written = 0;
    
    while (written < bytes_to_write) {
        // 获取当前连续可写空间大小
        size_t contiguous_space = getContiguousWriteSpace();
        size_t chunk_size = std::min(bytes_to_write - written, contiguous_space);
        
        if (chunk_size == 0) {
            break;
        }
        
        // 复制数据
        std::memcpy(buffer_.get() + write_pos_, src + written, chunk_size);
        
        // 更新位置
        write_pos_ = (write_pos_ + chunk_size) % capacity_;
        written += chunk_size;
        data_size_ += chunk_size;
    }
    
    if (written > 0) {
        not_empty_.notify_one();
    }
    
    return written;
}

size_t CircularBuffer::readInternal(void* data, size_t size) {
    if (size == 0 || data == nullptr) {
        return 0;
    }
    
    // 计算可读取的字节数
    size_t bytes_to_read = std::min(size, data_size_);
    
    if (bytes_to_read == 0) {
        return 0;
    }
    
    uint8_t* dest = static_cast<uint8_t*>(data);
    size_t read_bytes = 0;
    
    while (read_bytes < bytes_to_read) {
        // 获取当前连续可读数据大小
        size_t contiguous_data = getContiguousReadSpace();
        size_t chunk_size = std::min(bytes_to_read - read_bytes, contiguous_data);
        
        if (chunk_size == 0) {
            break;
        }
        
        // 复制数据
        std::memcpy(dest + read_bytes, buffer_.get() + read_pos_, chunk_size);
        
        // 更新位置
        read_pos_ = (read_pos_ + chunk_size) % capacity_;
        read_bytes += chunk_size;
        data_size_ -= chunk_size;
    }
    
    if (read_bytes > 0) {
        not_full_.notify_one();
    }
    
    return read_bytes;
}

size_t CircularBuffer::getContiguousWriteSpace() const {
    if (data_size_ == capacity_) {
        return 0;  // 缓冲区已满
    }
    
    if (write_pos_ >= read_pos_) {
        // 写位置在读位置之后或相等
        if (data_size_ == 0) {
            // 缓冲区为空，可以写到末尾
            return capacity_ - write_pos_;
        } else {
            // 有数据，可以写到末尾或者到读位置
            return capacity_ - write_pos_;
        }
    } else {
        // 写位置在读位置之前
        return read_pos_ - write_pos_;
    }
}

size_t CircularBuffer::getContiguousReadSpace() const {
    if (data_size_ == 0) {
        return 0;  // 缓冲区为空
    }
    
    if (read_pos_ < write_pos_) {
        // 读位置在写位置之前
        return write_pos_ - read_pos_;
    } else {
        // 读位置在写位置之后或相等
        return capacity_ - read_pos_;
    }
} 