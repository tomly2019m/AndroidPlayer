//
// Created by 唐良平 on 7/10/2025.
//
#ifndef QUEUE_H
#define QUEUE_H

#include <cstddef>       // for size_t
#include <mutex>
#include <condition_variable>

template<typename T, size_t Capacity>
class ThreadSafeQueue {
public:
    ThreadSafeQueue();
    ~ThreadSafeQueue();

    // 禁止拷贝和赋值
    ThreadSafeQueue(const ThreadSafeQueue&) = delete;
    ThreadSafeQueue& operator=(const ThreadSafeQueue&) = delete;

    // 入队（拷贝 / 移动）
    void enqueue(const T& item);
    void enqueue(T&& item);

    // 出队（阻塞）
    T dequeue();


    // 判断队列是否为空或已满
    bool empty() const;
    bool full() const;

    // 当前元素数量
    size_t size() const;

private:
    T buffer_[Capacity];             // 原始数组缓冲区
    size_t head_;                    // 出队位置
    size_t tail_;                    // 入队位置
    size_t count_;                   // 当前元素数量

    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
};

#endif // QUEUE_H
