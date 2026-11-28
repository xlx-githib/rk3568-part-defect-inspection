#pragma once
// 线程安全有界队列：满时丢最旧，保实时（对应 SRS FR-DPL-07）
// 搬自 rk3568-intrusion-detector/src/common/block_queue.hpp，改为显式 std:: 限定，
// 并记录累计丢弃数（判据「丢帧率 < 1%」需要这个数）。
//
// 命名约定（本项目统一）：
//   items        队列里装的元素
//   max_items    最多装几个
//   items_mutex  保护 items 的锁
//   items_ready  「有元素可取」的唤醒信号
// 原来叫 cv_ 的条件变量改名为 items_ready：cv 在视觉项目里几乎等同于 OpenCV 的
// 命名空间，读代码时容易串味。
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
    explicit BlockQueue(std::size_t capacity = 4)
        : max_items(capacity ? capacity : 1) {}

    // 生产者：满了丢最旧的（第一个元素），保证消费者拿到的永远是最新帧
    void push(T item) {
        std::lock_guard<std::mutex> guard(items_mutex);
        if (items.size() >= max_items) {
            items.pop_front();
            ++dropped_count;
        }
        items.push_back(std::move(item));
        items_ready.notify_one();
    }

    // 消费者：阻塞等 timeout_ms
    bool pop(T& out, int timeout_ms = 1000) {
        std::unique_lock<std::mutex> guard(items_mutex);
        if (!items_ready.wait_for(guard, std::chrono::milliseconds(timeout_ms),
                                  [this] { return !items.empty(); })) {
            return false;
        }
        out = std::move(items.front());
        items.pop_front();
        return true;
    }

    bool tryPop(T& out) {
        std::lock_guard<std::mutex> guard(items_mutex);
        if (items.empty()) return false;
        out = std::move(items.front());
        items.pop_front();
        return true;
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> guard(items_mutex);
        return items.size();
    }

    std::size_t capacity() const { return max_items; }

    // 累计因队满被丢掉的条数
    std::uint64_t dropped() const {
        std::lock_guard<std::mutex> guard(items_mutex);
        return dropped_count;
    }

    void clear() {
        std::lock_guard<std::mutex> guard(items_mutex);
        items.clear();
    }

private:
    std::size_t max_items;                  // 容量上限
    std::deque<T> items;                    // 待取元素，前端最旧
    mutable std::mutex items_mutex;         // 保护 items（mutable：const 方法里也要加锁）
    std::condition_variable items_ready;    // 有新元素时唤醒消费者
    std::uint64_t dropped_count = 0;        // 累计丢弃数
};

}  // namespace pdi
