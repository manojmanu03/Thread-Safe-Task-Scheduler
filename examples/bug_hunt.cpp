// Level 5: deadlock & bug-hunt reference.
//
// Each section shows the bug pattern (commented out — do NOT copy it) and
// the correct version. Compile with the project; run to see the semaphore
// bounded buffer work.
//
// Interviewer favorites and the one-line diagnosis:
//
// 1. LOST WAKEUP
//    Buggy:
//      // consumer:  if (!ready) cv.wait(lock);   // checks flag, then waits
//      // producer:  ready = true; cv.notify_one(); // no lock held
//    If the producer sets ready + notifies between the consumer's check and
//    its wait(), the notification is lost forever.
//    Fix: the predicate check and the wait must be atomic w.r.t. the flag
//    write — i.e. both under the same mutex (cv.wait(lock, pred)).
//
// 2. CHECK-THEN-ACT
//    Buggy:
//      // if (!q.empty()) { x = q.front(); q.pop(); }   // three separate locks
//    Another thread can pop between empty() and front(), or two consumers
//    can both pass the check and pop the same slot / underflow.
//    Fix: one lock_guard held across check + front + pop.
//
// 3. LOCK ORDERING
//    Buggy: thread 1 locks A then B; thread 2 locks B then A -> deadlock.
//    Fixes: (a) impose a global order (always A before B); (b) std::scoped_lock
//    which locks multiple mutexes deadlock-free: scoped_lock lk(a, b);
//
// 4. NOTIFY UNDER THE WRONG CONDITION
//    Buggy: one cv for both sides, notify_one on every push. A producer may
//    wake another producer (queue still full for it) while a waiting consumer
//    sleeps forever.
//    Fix: two CVs (not_full / not_empty) — what BoundedQueue does — or
//    notify_all when you can't target waiters precisely.
//
// 5. PRODUCER-CONSUMER BY HAND (mutex + semaphore, no cv)
//    Correct version below. Semaphores count "slots available" and
//    "items available"; the mutex only protects the buffer itself.

#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <iostream>
#include <mutex>
#include <optional>
#include <semaphore>
#include <thread>
#include <vector>

// Bounded buffer with mutex + two counting semaphores (C++20).
// empty_slots starts at capacity; filled starts at 0.
template <typename T>
class SemaphoreBuffer {
public:
    explicit SemaphoreBuffer(std::size_t cap)
        : buf_(cap), empty_slots_(cap), filled_(0) {}

    void push(T v) {
        empty_slots_.acquire();        // wait for a free slot
        {
            std::lock_guard<std::mutex> lk(m_);
            buf_[head_] = std::move(v);
            head_ = (head_ + 1) % buf_.size();
        }
        filled_.release();             // signal an item is available
    }

    std::optional<T> pop() {
        filled_.acquire();
        T v;
        {
            std::lock_guard<std::mutex> lk(m_);
            v = std::move(buf_[tail_]);
            tail_ = (tail_ + 1) % buf_.size();
        }
        empty_slots_.release();
        return v;
    }

private:
    std::vector<T> buf_;
    std::size_t head_ = 0, tail_ = 0;
    std::mutex m_;
    std::counting_semaphore<> empty_slots_;
    std::counting_semaphore<> filled_;
};

int main() {
    SemaphoreBuffer<int> buf(8);
    constexpr int N = 100'000;
    std::atomic<long long> sum{0};
    std::atomic<int> count{0};

    std::thread prod([&] {
        for (int i = 0; i < N; ++i) buf.push(i);
    });
    std::thread cons([&] {
        for (int i = 0; i < N; ++i) {
            auto v = buf.pop();
            sum += *v;
            count++;
        }
    });
    prod.join();
    cons.join();

    assert(count.load() == N);
    assert(sum.load() == static_cast<long long>(N) * (N - 1) / 2);
    std::cout << "semaphore bounded buffer OK (sum=" << sum.load() << ")\n";
    return 0;
}
