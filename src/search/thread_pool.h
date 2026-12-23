#pragma once

// A fixed set of worker threads that stay alive between jobs. The solver
// hands out work dozens of times per iteration, each job well under a
// millisecond; starting threads each time, or even waking sleeping ones,
// costs more than the work. So a worker that has just finished keeps
// looking for the next job for a short while before it goes to sleep.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace poker {

class ThreadPool {
public:
    explicit ThreadPool(int threads) : size_(threads < 1 ? 1 : threads) {
        for (int t = 1; t < size_; ++t) workers_.emplace_back([this, t] { loop(t); });
    }
    ~ThreadPool() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
            generation_.fetch_add(1);
        }
        wake_.notify_all();
        for (auto& w : workers_) w.join();
    }
    ThreadPool(const ThreadPool&) = delete;

    int size() const { return size_; }

    // Runs fn(item, thread) for item in [0, count), on all threads including
    // the caller's (thread 0), and returns when every item is done.
    //
    // With `fixed`, item i always goes to thread i % size(). The solver uses
    // that for river cards: a thread that worked on a card last time still
    // has that card's numbers close to hand.
    void run(int count, const std::function<void(int, int)>& fn, bool fixed = false) {
        if (size_ == 1 || count <= 1) {
            for (int i = 0; i < count; ++i) fn(i, 0);
            return;
        }
        job_ = &fn;
        fixed_ = fixed;
        count_ = count;
        next_.store(0);
        working_.store(size_ - 1);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            generation_.fetch_add(1);
        }
        if (sleepers_.load() > 0) wake_.notify_all();
        work(0);
        // Every worker reports in for every job, so none is ever still
        // inside an old job when the next one starts.
        while (working_.load() != 0) relax();
    }

private:
    static constexpr auto kStayAwake = std::chrono::milliseconds(2);

    static void relax() {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ __volatile__("yield");
#else
        std::this_thread::yield();
#endif
    }
    void work(int thread) {
        if (fixed_) {
            for (int item = thread; item < count_; item += size_) (*job_)(item, thread);
            return;
        }
        for (;;) {
            const int item = next_.fetch_add(1);
            if (item >= count_) return;
            (*job_)(item, thread);
        }
    }
    void loop(int thread) {
        long seen = 0;
        for (;;) {
            // Look for the next job without sleeping, for a short while.
            const auto until = std::chrono::steady_clock::now() + kStayAwake;
            int spins = 0;
            while (generation_.load() == seen) {
                relax();
                if (++spins % 256 == 0 && std::chrono::steady_clock::now() > until) break;
            }
            if (generation_.load() == seen) {
                std::unique_lock<std::mutex> lock(mutex_);
                sleepers_.fetch_add(1);
                wake_.wait(lock, [&] { return generation_.load() != seen; });
                sleepers_.fetch_sub(1);
            }
            seen = generation_.load();
            if (stop_) return;
            work(thread);
            working_.fetch_sub(1);
        }
    }

    int size_;
    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable wake_;
    const std::function<void(int, int)>* job_ = nullptr;
    std::atomic<int> next_{0}, working_{0}, sleepers_{0};
    std::atomic<long> generation_{0};
    int count_ = 0;
    bool fixed_ = false;
    std::atomic<bool> stop_{false};
};

}  // namespace poker
