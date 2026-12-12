#pragma once

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include "kernels.h"

namespace irodori {

/** Runs fn(i) for i in [0, n), the items taken in turn by threads() threads. */
template <typename F> void parallel_for(int64_t n, F && fn) {
    const int workers = (int) std::min<int64_t>(threads(), n);
    if (workers <= 1) {
        for (int64_t i = 0; i < n; i++) fn(i);
        return;
    }
    std::atomic<int64_t> next{0};
    auto work = [&] {
        for (int64_t i; (i = next.fetch_add(1)) < n;) fn(i);
    };
    std::vector<std::thread> pool;
    for (int w = 1; w < workers; w++) pool.emplace_back(work);
    work();
    for (std::thread & t : pool) t.join();
}

}  // namespace irodori
