#pragma once
// 线程安全有界队列：满时丢最旧，保实时（对应 SRS FR-DPL-07）
// 搬自 rk3568-intrusion-detector/src/common/block_queue.hpp，改为显式 std:: 限定，
// 并记录累计丢弃数（判据「丢帧率 < 1%」需要这个数）。
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

namespace pdi {

template <typename T>
class BlockQueue {
public:
    explicit BlockQueue(std::size_t cap = 4) : cap_(cap ? cap : 1) {}

    // 生产者：满了丢最旧的（第一个元素），保证消费者拿到的永远是最新帧
    void push(T v) {
        std::lock_guard<std::mutex> lock(m_);
        if (q_.size() >= cap_) {
            q_.pop_front();
            ++dropped_;
        }
        q_.push_back(std::move(v));
        cv_.notify_one();
    }

    // 消费者：阻塞等 timeout_ms
    bool pop(T& out, int timeout_ms = 1000) {
        std::unique_lock<std::mutex> lock(m_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !q_.empty(); })) {
            return false;
        }
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }

    bool tryPop(T& out) {
        std::lock_guard<std::mutex> lock(m_);
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(m_);
        return q_.size();
    }

    std::size_t capacity() const { return cap_; }

    // 累计因队满被丢掉的条数
    std::uint64_t dropped() const {
        std::lock_guard<std::mutex> lock(m_);
        return dropped_;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(m_);
        q_.clear();
    }

private:
    std::size_t cap_;
    std::deque<T> q_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::uint64_t dropped_ = 0;
};

}  // namespace pdi
