#pragma once
// 帧契约（HAL 的唯一数据载体）
//
// 设计要点：
//   1. 不依赖 OpenCV/Qt/相机 SDK —— 只用到标准库，算法层按需转换；
//   2. 所有权用「引用计数 + 归还回调」表达：owner 的最后一个持有者析构时，
//      后端把缓冲还给驱动（V4L2: QBUF / 大恒 SDK: QueueBuffer）。
//      复制 Frame 只是引用计数 +1，不拷贝像素，也不会提前归还；
//   3. 因此上层可以放心把 Frame 塞进队列、投递给多个消费者，只要都释放了
//      缓冲才会回到驱动手上。想提前归还就调 reset()。
#include <cstddef>
#include <cstdint>
#include <memory>

namespace pdi {

enum class PixelFormat {
    kUnknown = 0,
    kNV12,      // YUV420SP：Y 平面 + 交错 UV，字节数 = w*h*3/2
    kRGB888,
    kBGR888,
    kGRAY8,
    kBAYERRG8,  // 大恒工业相机常见裸格式，需 ISP/去马赛克
};

const char* pixelFormatName(PixelFormat format);

// 单帧字节数（含 stride padding）。NV12 按 3/2 计算，其余按 bpp。
std::size_t frameBytes(PixelFormat format, uint32_t width, uint32_t height);

// 像素格式的通道数（NV12/BAYER 返回 0，表示「不能按 bpp 线性访问」）
int channelCount(PixelFormat format);

struct Frame {
    uint8_t* data = nullptr;      // 首地址（可能来自 mmap，不可 delete）
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;          // 每行字节数，可能 > width*bpp
    PixelFormat format = PixelFormat::kUnknown;
    int64_t timestamp_ns = 0;     // 采集时刻（steady_clock）
    uint64_t frame_id = 0;        // 后端单调递增
    // 所有权令牌。后端创建它时绑定「归还动作」，引用计数归零即归还。
    std::shared_ptr<void> owner;

    bool valid() const {
        return data != nullptr && width > 0 && height > 0 && stride > 0;
    }

    std::size_t sizeBytes() const {
        return static_cast<std::size_t>(stride) * height;
    }

    // 当前有几个使用者。>1 说明有别的模块还拿着这块缓冲，后端不能回收。
    long refCount() const { return owner ? owner.use_count() : 0; }

    // 提前归还（或清空）。之后 data 置空，再用就是 bug。
    void reset() {
        data = nullptr;
        width = 0;
        height = 0;
        stride = 0;
        format = PixelFormat::kUnknown;
        timestamp_ns = 0;
        frame_id = 0;
        owner.reset();
    }
};

}  // namespace pdi
