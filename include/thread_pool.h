#pragma once

#include <bounded_queue.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Level 2: fixed-size thread pool on top of BoundedQueue.
//
// Design notes for reviewers:
//  - submit() wraps any callable (including move-only ones) in a
//    std::packaged_task held by a shared_ptr. The queued item is a small
//    copyable lambda that dereferences the shared_ptr, which sidesteps
//    std::function's copyability requirement while still giving each task
//    its own shared state.
//  - Exceptions thrown by the user's callable are captured by
//    packaged_task into the returned future; they never escape the worker.
//  - shutdown() closes the queue gracefully: workers finish queued tasks,
//    then observe nullopt and exit. shutdown_now() discards queued tasks.
//  - The destructor calls shutdown() and joins every worker. If the
//    destructor runs on a worker thread we must not join ourselves, so we
//    detect that case and detach instead.
class ThreadPool {
public:
    explicit ThreadPool(std::size_t num_threads)
        : queue_(num_threads * 4) {  // bounded backlog; tune as needed
        if (num_threads == 0) {
            throw std::invalid_argument("ThreadPool needs at least 1 thread");
        }
        workers_.reserve(num_threads);
        for (std::size_t i = 0; i < num_threads; ++i) {
            workers_.emplace_back([this] { worker_loop(); });
        }
    }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    ~ThreadPool() { shutdown(); }

    // Submits f(args...) and returns a future for its result.
    // After shutdown begins, the callable is NOT run; the returned future
    // becomes ready with std::future_error(broken_promise) when the
    // packaged_task is destroyed without being invoked. This is the
    // defined failure mode — callers should check pool state or catch.
    template <typename F, typename... Args>
    auto submit(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<std::decay_t<F>, Args...>> {
        using R = std::invoke_result_t<std::decay_t<F>, Args...>;

        // packaged_task<R()> invoked with no args; we bake the real
        // callable + arguments into a move-capturing lambda so move-only
        // types work. std::apply on an rvalue tuple forwards elements as
        // rvalues.
        auto task = std::make_shared<
            std::packaged_task<R()>>(
            [f = std::forward<F>(f),
             args = std::make_tuple(std::forward<Args>(args)...)]() mutable -> R {
                return std::apply(std::move(f), std::move(args));
            });

        std::future<R> result = task->get_future();

        if (stopping_.load(std::memory_order_acquire)) {
            return result;  // task destroyed -> broken_promise
        }

        // The queued lambda is copyable (only captures a shared_ptr), so it
        // fits in std::function<void()> inside the queue.
        queue_.push([task]() mutable { (*task)(); });
        return result;
    }

    // Graceful: finish already-queued tasks, then stop workers.
    void shutdown() {
        bool expected = false;
        if (!stopping_.compare_exchange_strong(expected, true)) {
            return;  // already shutting down
        }
        queue_.close();
        join_workers();
    }

    // Immediate: discard queued tasks; running tasks finish.
    void shutdown_now() {
        bool expected = false;
        if (!stopping_.compare_exchange_strong(expected, true)) {
            return;
        }
        queue_.close_and_clear();
        join_workers();
    }

private:
    void worker_loop() {
        while (auto task = queue_.pop()) {
            try {
                (*task)();
            } catch (...) {
                // Should never happen for packaged_task, but never let an
                // exception kill a worker thread.
            }
        }
    }

    void join_workers() {
        for (auto& t : workers_) {
            if (t.joinable()) {
                // If shutdown() is called from inside a worker (e.g. a task
                // destroys the pool), joining ourselves would deadlock.
                // Detach self instead; the process is presumably exiting.
                if (t.get_id() == std::this_thread::get_id()) {
                    t.detach();
                } else {
                    t.join();
                }
            }
        }
        workers_.clear();
    }

    BoundedQueue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
    std::atomic<bool> stopping_{false};
};
