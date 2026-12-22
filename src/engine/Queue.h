// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace omc {

// Bounded blocking queue between two pipeline stages.
template <class T> class Queue {
public:
    explicit Queue(size_t cap) : m_cap(cap) {}
    bool push(T v)
    {
        std::unique_lock l(m_mutex);
        m_space.wait(l, [&] { return m_closed || m_items.size() < m_cap; });
        if (m_closed) return false;
        m_items.push_back(std::move(v));
        m_data.notify_one();
        return true;
    }
    std::optional<T> pop() // nullopt once closed and drained
    {
        std::unique_lock l(m_mutex);
        m_data.wait(l, [&] { return m_closed || !m_items.empty(); });
        if (m_items.empty()) return {};
        T v = std::move(m_items.front());
        m_items.pop_front();
        m_space.notify_one();
        return v;
    }
    void close() { std::lock_guard l(m_mutex); m_closed = true; m_data.notify_all(); m_space.notify_all(); }
    void abort() { std::lock_guard l(m_mutex); m_closed = true; m_items.clear(); m_data.notify_all(); m_space.notify_all(); }
private:
    std::mutex m_mutex;
    std::condition_variable m_data, m_space;
    std::deque<T> m_items;
    size_t m_cap;
    bool m_closed = false;
};

} // namespace omc
