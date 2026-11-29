#pragma once
// 相机抽象层接口（本期最核心的交付物）
//
// 上层只认这里：换相机 = 新增一个实现类，算法/判定/界面/统计不改。
//   已有：MockCameraSource（无相机调试）、V4l2Backend（OV13850，板端）
//   待补：DahengBackend（GigE / USB3，Galaxy 或 Aravis）
#include <cstdint>
#include <string>
#include <vector>

#include "common/frame.hpp"

namespace pdi {

struct Resolution {
    uint32_t width = 0;
    uint32_t height = 0;
};

// 数值范围。单位由后端定义，上层不得假设（V4L2 曝光单位是「行」，Galaxy 是 μs）
struct ValueRange {
    double min = 0;
    double max = 0;
    double step = 0;
    bool empty() const { return max <= min; }
};

// 后端能力：启动时据此校验配置、填充界面下拉框。
// 这样代码里不出现 1920x1080 / NV12 之类硬编码。
struct CameraCapability {
    std::string backend;                 // "mock" / "v4l2" / "daheng"
    std::vector<Resolution> resolutions;  // 支持的分辨率（按后端枚举结果）
    std::vector<PixelFormat> formats;     // 支持的像素格式
    ValueRange fps;
    ValueRange exposure;
    std::string exposure_unit;            // "行" / "us"
    ValueRange gain;
    std::string gain_unit;                // "倍数" / "dB"
    bool supports_hw_trigger = false;     // 是否支持相机侧 IO 硬触发
    bool supports_roi = false;            // 是否支持硬件 ROI / 抽行 / 合并
    std::string note;                     // 界面提示用（例如「未适配」）
};

// 打开参数：配置 + 能力校验后的结果
struct CameraParams {
    std::string device;      // 后端专属设备标识：V4L2 用 /dev/videoX，大恒用相机序列号
    uint32_t width = 0;
    uint32_t height = 0;
    PixelFormat format = PixelFormat::kUnknown;
    double fps = 0;
    double exposure = 0;
    double gain = 0;
    int buffer_count = 6;    // 驱动缓冲数（SRS：>= 最慢链路深度 + 2）
    // 图像翻转：模组倒装时必须开，否则画面上下颠倒。
    // 由后端用 sensor 寄存器实现（V4L2 的 HFLIP/VFLIP 控制），不额外拷贝像素。
    bool flip_horizontal = false;
    bool flip_vertical = false;
};

// 校验参数是否被后端支持；不通过时写 error_message（供界面直接显示）
bool validateParams(const CameraCapability& caps, const CameraParams& params,
                    std::string* error_message);

// 运行期统计。各后端都要能填这份数据，
// 回归用例靠它断言「产出帧数 == 归还帧数」（= 没有漏归还）。
struct CameraStats {
    std::uint64_t produced = 0;    // 后端已产出的帧数
    std::uint64_t released = 0;    // 已归还驱动的次数
    std::uint64_t starved = 0;     // 无空闲缓冲 / 归还失败等异常次数
    int peak_inflight = 0;         // 峰值借出帧数
    std::size_t pool_size = 0;     // 驱动缓冲个数
    std::uint64_t timeouts = 0;    // 取帧超时次数
};

class ICameraSource {
public:
    virtual ~ICameraSource() = default;

    // 打开设备并按 params 配置。失败返回 false 并写 error_message。
    virtual bool open(const CameraParams& params, std::string* error_message) = 0;

    // 取一帧。成功时 out 持有缓冲，用完 reset() 或析构即归还。
    // 超时/无空闲缓冲返回 false（调用方决定是否重连）。
    virtual bool getFrame(Frame& out, int timeout_ms = 1000) = 0;

    virtual void close() = 0;

    virtual const CameraCapability& capability() const = 0;

    virtual CameraStats stats() const = 0;

    // 后端标识，用于日志与配置分节（camera.type 必须与之一致）
    const std::string& name() const { return capability().backend; }
};

}  // namespace pdi
