#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace poker {

// Runs fn(begin, end, thread) over [0, n) in chunks handed out to `threads`
// workers. Chunks keep the workers balanced when items differ in cost.
template <class Fn>
void parallel_for(size_t n, int threads, size_t chunk, Fn&& fn) {
    std::atomic<size_t> next{0};
    auto work = [&](int thread) {
        for (;;) {
            const size_t begin = next.fetch_add(chunk);
            if (begin >= n) return;
            fn(begin, std::min(n, begin + chunk), thread);
        }
    };
    std::vector<std::thread> pool;
    for (int t = 1; t < threads; ++t) pool.emplace_back(work, t);
    work(0);
    for (auto& thread : pool) thread.join();
}

}  // namespace poker
