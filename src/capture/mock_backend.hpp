#pragma once
// Mock 后端：不接任何相机，按固定帧率合成测试图像。
//
// 作用有两个：
//   1. 桌面端就能把「取帧 → 队列 → 消费 → 归还」整条链路跑通；
//   2. 给帧所有权模型做回归：测试断言「产出帧数 == 归还帧数」。
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "capture/icamera_source.hpp"

namespace pdi {

// 模拟驱动的缓冲池。真实后端里这里是 mmap 出来的 src buffers。
struct MockPool {
    struct Slot {
        std::vector<uint8_t> bytes;    // 这块缓冲的像素数据
        bool in_use = false;           // 已借出期间，驱动不能覆盖它
    };
    std::vector<Slot> slots;
    std::mutex pool_mutex;             // 保护下面所有字段
    std::uint64_t released_count = 0;  // 已归还次数
    std::uint64_t starved_count = 0;   // 无空闲缓冲的次数（= DMA 饥饿）
    int inflight_count = 0;            // 当前借出未归还的帧数
    int peak_inflight_count = 0;       // 历史峰值

    void releaseSlot(int slot_index);
};

// 每个 Frame 携带一个 token，引用计数归零时析构 → 归还缓冲
struct MockSlotToken {
    std::shared_ptr<MockPool> pool;
    int slot_index = -1;
    ~MockSlotToken();
};

class MockCameraSource : public ICameraSource {
public:
    struct Stats {
        std::uint64_t produced = 0;
        std::uint64_t released = 0;
        std::uint64_t starved = 0;
        int peak_inflight = 0;
        std::size_t pool_size = 0;
    };

    // pool_size 模拟驱动缓冲个数（SRS 要求 >= 最慢链路深度 + 2）
    explicit MockCameraSource(int pool_size = 6);
    ~MockCameraSource() override;

    bool open(const CameraParams& params, std::string* error_message) override;
    bool getFrame(Frame& out, int timeout_ms = 1000) override;
    void close() override;
    const CameraCapability& capability() const override { return caps; }

    Stats stats() const;

private:
    bool fillPattern(int slot_index, uint64_t frame_id);

    std::shared_ptr<MockPool> pool;
    CameraCapability caps;
    CameraParams params;
    bool opened = false;
    uint32_t stride = 0;
    std::size_t frame_size = 0;
    uint64_t next_frame_id = 0;
    int64_t next_deadline = 0;         // 下一帧应产出的时刻（steady_clock 纳秒）
    std::uint64_t produced_count = 0;
};

}  // namespace pdi
