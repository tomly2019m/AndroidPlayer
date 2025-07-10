//
// Created by 唐良平 on 7/10/2025.
//
#ifndef QUEUE_H
#define QUEUE_H

#include <cstddef>       // for size_t
#include <mutex>
#include <condition_variable>
#include <new>
#include <stdexcept>

template<typename T>
class ThreadSafeQueue {
public:
    ThreadSafeQueue(size_t capacity);
    ~ThreadSafeQueue();

    // 禁止拷贝和赋值
    ThreadSafeQueue(const ThreadSafeQueue&) = delete;
    ThreadSafeQueue& operator=(const ThreadSafeQueue&) = delete;

    // 入队（拷贝 / 移动）
    void enqueue(const T& item);
    void enqueue(T&& item);

    // 出队（阻塞）
    T dequeue();
    
    // 非阻塞出队
    bool tryDequeue(T& item);

    // 判断队列是否为空或已满
    bool empty() const;
    bool full() const;

    // 当前元素数量
    size_t size() const;

private:
    T* buffer_;             // 原始数组缓冲区
    size_t capacity_;
    size_t head_;                    // 出队位置
    size_t tail_;                    // 入队位置
    size_t count_;                   // 当前元素数量

    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
};

template<typename T>
ThreadSafeQueue<T>::ThreadSafeQueue(size_t capacity)
        : buffer_(nullptr), capacity_(capacity), head_(0), tail_(0), count_(0) {
    if (capacity_ == 0) {
        throw std::invalid_argument("Capacity cannot be zero");
    }
    buffer_ = new T[capacity_];
}

template<typename T>
ThreadSafeQueue<T>::~ThreadSafeQueue() {
    delete[] buffer_;
}

template<typename T>
void ThreadSafeQueue<T>::enqueue(const T& item) {
    std::unique_lock<std::mutex> lock(mutex_);
    not_full_.wait(lock, [this]() { return count_ < capacity_; });

    buffer_[tail_] = item;  // 使用拷贝
    tail_ = (tail_ + 1) % capacity_;
    ++count_;

    not_empty_.notify_one();
}

template<typename T>
void ThreadSafeQueue<T>::enqueue(T&& item) {
    std::unique_lock<std::mutex> lock(mutex_);
    not_full_.wait(lock, [this]() { return count_ < capacity_; });

    buffer_[tail_] = std::move(item);
    tail_ = (tail_ + 1) % capacity_;
    ++count_;

    not_empty_.notify_one();
}

template<typename T>
T ThreadSafeQueue<T>::dequeue() {
    std::unique_lock<std::mutex> lock(mutex_);
    not_empty_.wait(lock, [this]() { return count_ > 0; });

    T item = std::move(buffer_[head_]);
    head_ = (head_ + 1) % capacity_;
    --count_;

    not_full_.notify_one();
    return item;
}

template<typename T>
bool ThreadSafeQueue<T>::tryDequeue(T& item) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    if (count_ == 0) {
        return false;  // 队列为空
    }
    
    item = std::move(buffer_[head_]);
    head_ = (head_ + 1) % capacity_;
    --count_;

    not_full_.notify_one();
    return true;
}

template<typename T>
bool ThreadSafeQueue<T>::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_ == 0;
}

template<typename T>
bool ThreadSafeQueue<T>::full() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_ == capacity_;
}

template<typename T>
size_t ThreadSafeQueue<T>::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}

#endif // QUEUE_H
