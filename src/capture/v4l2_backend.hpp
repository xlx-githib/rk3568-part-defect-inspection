#pragma once
// V4L2 后端：RK3568 上的 OV13850（MIPI CSI-2），也能接普通 UVC 摄像头。
//
// 只参与 Linux 构建（CMake 里按 UNIX 条件加入）。Windows 下 pdi_app 里
// 创建它只会得到一句「该平台未编译 V4L2 后端」。
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "capture/icamera_source.hpp"

namespace pdi {

struct V4l2Device;   // 定义在 .cpp：持有 fd 与 mmap 缓冲，帧令牌共享它

class V4l2Backend : public ICameraSource {
public:
    // buffer_count：向驱动申请的缓冲个数
    explicit V4l2Backend(int buffer_count = 6);
    ~V4l2Backend() override;

    bool open(const CameraParams& params, std::string* error_message) override;
    bool getFrame(Frame& out, int timeout_ms = 1000) override;
    void close() override;
    const CameraCapability& capability() const override { return caps; }
    CameraStats stats() const override;

private:
    bool probeCapability(int fd, bool use_mplane, std::string* error_message);
    void applyControls(int fd, const CameraParams& open_params);

    CameraCapability caps;
    CameraParams params;
    std::shared_ptr<V4l2Device> device;
    int buffer_capacity = 6;                  // 向驱动申请的缓冲个数
    bool opened = false;
    uint32_t stride = 0;
    std::uint64_t next_frame_id = 0;
    std::atomic<std::uint64_t> dequeued_count{0};
    std::atomic<std::uint64_t> timeout_count{0};
};

}  // namespace pdi
