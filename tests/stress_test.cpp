// Level 3: correctness under stress.
//
// Build & run:
//   cmake -B build -DCMAKE_BUILD_TYPE=Release
//   cmake --build build --target stress_test
//   ./build/stress_test            (or stress_test.exe on Windows)
//
// Sanitizers (clang/gcc on Linux or clang-cl on Windows):
//   cmake -B build-san -DCMAKE_CXX_FLAGS="-fsanitize=thread,address -g"
//   cmake --build build-san --target stress_test
//   ./build-san/stress_test
//
// 8 producers / 8 consumers, 1M items, checksum must match exactly.

#include <bounded_queue.h>
#include <thread_pool.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

static constexpr std::size_t kProducers = 8;
static constexpr std::size_t kConsumers = 8;
static constexpr std::size_t kItemsPerProducer = 125'000;  // 1M total
static constexpr std::size_t kCapacity = 1024;

int main() {
    // ---- Stress: 8 producers, 8 consumers, 1M items ----
    {
        BoundedQueue<std::uint64_t> q(kCapacity);
        std::atomic<std::uint64_t> checksum{0};
        std::atomic<std::size_t> consumed{0};
        std::atomic<bool> producer_failed{false};

        auto producer = [&](std::size_t id) {
            for (std::size_t i = 0; i < kItemsPerProducer; ++i) {
                // Unique, order-independent payload: id * stride + i
                std::uint64_t v = id * kItemsPerProducer + i;
                if (!q.push(v)) {
                    producer_failed = true;
                    return;
                }
            }
        };

        auto consumer = [&] {
            while (auto v = q.pop()) {
                checksum.fetch_add(*v, std::memory_order_relaxed);
                consumed.fetch_add(1, std::memory_order_relaxed);
            }
        };

        std::vector<std::thread> producers, consumers;
        for (std::size_t i = 0; i < kProducers; ++i)
            producers.emplace_back(producer, i);
        for (std::size_t i = 0; i < kConsumers; ++i)
            consumers.emplace_back(consumer);

        for (auto& t : producers) t.join();
        q.close();  // consumers drain remaining items, then see nullopt
        for (auto& t : consumers) t.join();

        assert(!producer_failed.load());
        assert(consumed.load() == kProducers * kItemsPerProducer);

        std::uint64_t expected = 0;
        for (std::uint64_t i = 0; i < kProducers * kItemsPerProducer; ++i)
            expected += i;
        assert(checksum.load() == expected);
        std::cout << "stress_test: 1M items, checksum OK\n";
    }

    // ---- Shutdown under load ----
    {
        BoundedQueue<int> q(16);
        std::atomic<bool> stop{false};
        std::atomic<std::size_t> pops{0};

        auto producer = [&] {
            int i = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                q.try_push(i++);  // drop on full; we're testing close()
            }
        };
        auto consumer = [&] {
            while (q.pop()) ++pops;
        };

        std::vector<std::thread> ts;
        for (int i = 0; i < 4; ++i) ts.emplace_back(producer);
        for (int i = 0; i < 4; ++i) ts.emplace_back(consumer);

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stop = true;
        q.close_and_clear();

        for (auto& t : ts) t.join();
        std::cout << "stress_test: shutdown under load OK (pops="
                  << pops.load() << ")\n";
    }

    // ---- Edge cases ----
    {
        // capacity 1
        BoundedQueue<int> q1(1);
        assert(q1.try_push(42));
        assert(!q1.try_push(43));
        assert(q1.pop().value() == 42);
        q1.close();
        assert(!q1.pop().has_value());

        // closed empty queue
        BoundedQueue<int> q2(4);
        q2.close();
        assert(!q2.pop().has_value());
        assert(!q2.push(1));

        // try_pop on empty
        int out = 0;
        assert(!q2.try_pop(out));

        std::cout << "stress_test: edge cases OK\n";
    }

    // exception inside a task reaches the future, pool survives
    {
        ThreadPool pool(2);
        auto bad = pool.submit([] { throw std::runtime_error("boom"); });
        auto good = pool.submit([] { return 7; });
        bool threw = false;
        try {
            bad.get();
        } catch (const std::runtime_error& e) {
            threw = std::string(e.what()) == "boom";
        }
        assert(threw);
        assert(good.get() == 7);
        pool.shutdown();
        std::cout << "stress_test: task exception OK\n";
    }

    // rapid create/destroy in a loop
    for (int i = 0; i < 200; ++i) {
        ThreadPool pool(4);
        auto f = pool.submit([i] { return i * 2; });
        assert(f.get() == i * 2);
    }
    std::cout << "stress_test: pool create/destroy x200 OK\n";

    // move-only callable
    {
        ThreadPool pool(2);
        auto f = pool.submit([](std::unique_ptr<int> p) { return *p + 1; },
                             std::make_unique<int>(41));
        assert(f.get() == 42);
    }
    std::cout << "stress_test: move-only callable OK\n";

    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
