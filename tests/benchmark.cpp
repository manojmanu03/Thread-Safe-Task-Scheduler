// Level 4: measure throughput vs a single-threaded baseline.
//
// For each task size (1us, 100us, 10ms simulated work), runs K tasks on a
// pool of N threads and on one thread, prints tasks/sec and speedup, and
// notes where speedup flattens and why.
//
// Improvement ideas to try (measure each):
//   - batch dequeue: workers pop several tasks per lock acquisition
//   - per-worker queues + work stealing
//   - lock-free SPSC ring buffer for 1-producer/1-consumer
//   - fewer wakeups: notify only when a worker is actually idle

#include <thread_pool.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

static double bench_serial(std::chrono::microseconds work, int count) {
    auto t0 = Clock::now();
    volatile std::uint64_t sink = 0;
    for (int i = 0; i < count; ++i) {
        auto end = Clock::now() + work;
        while (Clock::now() < end) {}  // burn CPU for `work`
        sink += i;
    }
    auto t1 = Clock::now();
    (void)sink;
    return std::chrono::duration<double>(t1 - t0).count();
}

static double bench_pool(ThreadPool& pool, std::chrono::microseconds work,
                         int count) {
    auto t0 = Clock::now();
    std::vector<std::future<void>> futs;
    futs.reserve(count);
    for (int i = 0; i < count; ++i) {
        futs.push_back(pool.submit([work] {
            auto end = Clock::now() + work;
            while (Clock::now() < end) {}
        }));
    }
    for (auto& f : futs) f.get();
    auto t1 = Clock::now();
    return std::chrono::duration<double>(t1 - t0).count();
}

int main() {
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int n_threads = std::max(2, hw);
    ThreadPool pool(n_threads);

    struct Case { const char* name; std::chrono::microseconds work; int count; };
    const Case cases[] = {
        {"1us  ", std::chrono::microseconds(1),   200'000},
        {"100us", std::chrono::microseconds(100),  20'000},
        {"10ms ", std::chrono::milliseconds(10),      400},
    };

    std::printf("%-6s %10s %10s %8s %8s\n", "task", "serial_s", "pool_s",
                "ser/s", "pool/s");
    for (const auto& c : cases) {
        double ts = bench_serial(c.work, c.count);
        double tp = bench_pool(pool, c.work, c.count);
        std::printf("%-6s %10.3f %10.3f %8.0f %8.0f\n", c.name, ts, tp,
                    c.count / ts, c.count / tp);
    }

    std::printf("\nPool size: %d threads. Speedup flattens for tiny tasks\n"
                "because queue+context-switch overhead dominates the work.\n"
                "Try: batch dequeue, work stealing, or run tiny tasks inline.\n",
                n_threads);
    return 0;
}
