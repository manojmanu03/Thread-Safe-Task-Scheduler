#pragma once

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <queue>
#include <stdexcept>
#include <utility>

// Level 1: bounded, thread-safe queue.
//
// Design notes for reviewers:
//  - One mutex guards the queue, capacity, and closed flag.
//  - Two condition variables: not_full_ (waited on by producers) and
//    not_empty_ (waited on by consumers). Using two CVs avoids waking the
//    wrong side of the queue.
//  - Every wait uses a predicate. cv.wait(lock, pred) is equivalent to
//    while (!pred()) wait(lock); and survives spurious wakeups.
//  - push/pop take std::unique_lock because condition_variable::wait
//    requires it; the mutex is still std::mutex underneath.
//  - size() is only a point-in-time snapshot; never use it to make
//    decisions about subsequent push/pop calls.
template <typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(std::size_t capacity)
        : capacity_(capacity) {
        if (capacity == 0) {
            throw std::invalid_argument("BoundedQueue capacity must be > 0");
        }
    }

    BoundedQueue(const BoundedQueue&) = delete;
    BoundedQueue& operator=(const BoundedQueue&) = delete;

    // Blocks while the queue is full. Returns false if the queue was
    // closed before the item could be pushed.
    bool push(T value) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_full_.wait(lock, [&] { return queue_.size() < capacity_ || closed_; });
        if (closed_) {
            return false;
        }
        queue_.push(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    // Blocks while the queue is empty. Returns std::nullopt once the queue
    // is closed AND drained.
    std::optional<T> pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait(lock, [&] { return !queue_.empty() || closed_; });
        if (queue_.empty()) {
            return std::nullopt;  // closed and drained
        }
        T value = std::move(queue_.front());
        queue_.pop();
        not_full_.notify_one();
        return value;
    }

    bool try_push(T value) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || queue_.size() >= capacity_) {
            return false;
        }
        queue_.push(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    bool try_pop(T& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        out = std::move(queue_.front());
        queue_.pop();
        not_full_.notify_one();
        return true;
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }

    bool closed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    // Wakes every blocked producer and consumer. Producers fail their
    // pushes; consumers drain remaining items and then observe nullopt.
    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        not_full_.notify_all();
        not_empty_.notify_all();
    }

    // Like close(), but also discards queued items. Used by the pool's
    // "shutdown now" mode.
    void close_and_clear() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            std::queue<T> empty;
            queue_.swap(empty);
        }
        not_full_.notify_all();
        not_empty_.notify_all();
    }

private:
    std::queue<T> queue_;
    mutable std::mutex mutex_;
    std::condition_variable not_full_;
    std::condition_variable not_empty_;
    std::size_t capacity_;
    bool closed_ = false;
};
