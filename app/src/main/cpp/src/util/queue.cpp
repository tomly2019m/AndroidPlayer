//
// Created by 唐良平 on 7/10/2025.
//

#include "util/queue.h"

template<typename T, size_t Capacity>
ThreadSafeQueue<T, Capacity>::ThreadSafeQueue()
        : head_(0), tail_(0), count_(0) {}

template<typename T, size_t Capacity>
ThreadSafeQueue<T, Capacity>::~ThreadSafeQueue() = default;

template<typename T, size_t Capacity>
void ThreadSafeQueue<T, Capacity>::enqueue(T&& item) {
    std::unique_lock<std::mutex> lock(mutex_);
    not_full_.wait(lock, [this]() { return count_ < Capacity; });

    buffer_[tail_] = std::move(item);
    tail_ = (tail_ + 1) % Capacity;
    ++count_;

    not_empty_.notify_one();
}

template<typename T, size_t Capacity>
T ThreadSafeQueue<T, Capacity>::dequeue() {
    std::unique_lock<std::mutex> lock(mutex_);
    not_empty_.wait(lock, [this]() { return count_ > 0; });

    T item = std::move(buffer_[head_]);
    head_ = (head_ + 1) % Capacity;
    --count_;

    not_full_.notify_one();
    return item;
}

template<typename T, size_t Capacity>
bool ThreadSafeQueue<T, Capacity>::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_ == 0;
}

template<typename T, size_t Capacity>
bool ThreadSafeQueue<T, Capacity>::full() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_ == Capacity;
}

template<typename T, size_t Capacity>
size_t ThreadSafeQueue<T, Capacity>::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}





