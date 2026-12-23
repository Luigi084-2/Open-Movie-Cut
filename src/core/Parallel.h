// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <functional>
#include <thread>
#include <vector>

namespace omc {
// Calls fn(0) .. fn(n - 1), spread over every core.
inline void parallelFor(int n, const std::function<void(int)> &fn, int threads = 0)
{
    if (threads <= 0) threads = int(std::max(1u, std::thread::hardware_concurrency()));
    std::atomic<int> next{0};
    auto work = [&] { for (int i; (i = next.fetch_add(4)) < n;) for (int k = i; k < std::min(n, i + 4); ++k) fn(k); };
    std::vector<std::thread> t;
    for (int i = 1; i < std::min(threads, (n + 3) / 4); ++i) t.emplace_back(work);
    work();
    for (auto &x : t) x.join();
}
} // namespace omc
