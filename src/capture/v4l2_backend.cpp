// V4L2 后端实现
//
// 流程与 rk3568-intrusion-detector 里已验证的一致：
//   VIDIOC_QUERYCAP → ENUM_FMT/FRAMESIZES/FRAMEINTERVALS → S_FMT(NV12)
//   → REQBUFS → QUERYBUF + mmap → QBUF×N → STREAMON
//   → poll + DQBUF 取帧 → 引用计数归零时 QBUF 归还
//
// 与旧实现的差别只有一个：不再「取到就立刻 QBUF」，而是把 QBUF 交给帧令牌的
// 析构函数，这样上层持有 Frame 期间缓冲不会被驱动覆盖。
#include "capture/v4l2_backend.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <mutex>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/videodev2.h>

#include "common/log.hpp"

using namespace std;

namespace pdi {
namespace {

int xioctl(int fd, unsigned long request, void* argument) {
    int result = 0;
    do {
        result = ioctl(fd, request, argument);
    } while (result == -1 && errno == EINTR);   // 被信号打断就重试
    return result;
}

int64_t currentTimeNs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

int64_t timevalToNs(const timeval& value) {
    return static_cast<int64_t>(value.tv_sec) * 1000000000LL + value.tv_usec * 1000LL;
}

// V4L2 四字符编码 → 项目内部像素格式；映射不了就返回 Unknown（跳过该格式）
PixelFormat toPixelFormat(uint32_t fourcc) {
    switch (fourcc) {
        case V4L2_PIX_FMT_NV12:
        case V4L2_PIX_FMT_NV12M: return PixelFormat::kNV12;
        case V4L2_PIX_FMT_RGB24: return PixelFormat::kRGB888;
        case V4L2_PIX_FMT_BGR24: return PixelFormat::kBGR888;
        case V4L2_PIX_FMT_GREY: return PixelFormat::kGRAY8;
        case V4L2_PIX_FMT_SRGGB8:
        case V4L2_PIX_FMT_SBGGR8:
        case V4L2_PIX_FMT_SGBRG8:
        case V4L2_PIX_FMT_SGRBG8: return PixelFormat::kBAYERRG8;
        default: return PixelFormat::kUnknown;
    }
}

uint32_t toV4l2Format(PixelFormat format) {
    switch (format) {
        case PixelFormat::kNV12: return V4L2_PIX_FMT_NV12;
        case PixelFormat::kRGB888: return V4L2_PIX_FMT_RGB24;
        case PixelFormat::kBGR888: return V4L2_PIX_FMT_BGR24;
        case PixelFormat::kGRAY8: return V4L2_PIX_FMT_GREY;
        default: return 0;
    }
}

}  // namespace

struct V4l2Buffer {
    void* start = nullptr;
    size_t length = 0;
};

// fd 与 mmap 缓冲的持有者。帧令牌也持有它，
// 因此「上层还拿着帧」时设备不会被析构，fd 不会被关掉。
struct V4l2Device {
    int fd = -1;
    bool use_mplane = false;
    bool streaming = false;
    vector<V4l2Buffer> buffers;
    mutex queue_mutex;
    atomic<uint64_t> requeued{0};
    atomic<uint64_t> queue_failures{0};
    // 在途帧计数：DQBUF 成功 +1，归还驱动 -1。用于断言「同时借出不超过池大小」
    atomic<int> inflight{0};
    atomic<int> peak_inflight{0};

    ~V4l2Device() { shutdown(); }

    uint32_t bufferType() const {
        return use_mplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
                          : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    }

    // 把缓冲还给驱动（V4L2 的 QBUF），对应大恒 SDK 的 QueueBuffer
    bool queueBuffer(int index) {
        lock_guard<mutex> guard(queue_mutex);
        if (fd < 0 || index < 0) return false;
        v4l2_buffer buffer{};
        v4l2_plane planes[1]{};
        buffer.type = bufferType();
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = static_cast<uint32_t>(index);
        if (use_mplane) {
            buffer.m.planes = planes;
            buffer.length = 1;   // multiplanar 下 length 表示 plane 个数
        }
        const bool ok = xioctl(fd, VIDIOC_QBUF, &buffer) >= 0;
        if (ok) {
            requeued.fetch_add(1);
        } else {
            queue_failures.fetch_add(1);
            PDI_LOGE("v4l2", "QBUF 缓冲 %d 失败：%s", index, strerror(errno));
        }
        return ok;
    }

    void shutdown() {
        if (fd < 0) return;
        if (streaming) {
            uint32_t type = bufferType();
            xioctl(fd, VIDIOC_STREAMOFF, &type);
            streaming = false;
        }
        for (auto& buffer : buffers) {
            if (buffer.start) munmap(buffer.start, buffer.length);
        }
        buffers.clear();
        ::close(fd);
        fd = -1;
    }
};

// 每个 Frame 带一个令牌，引用计数归零析构 → 归还驱动
struct V4l2FrameToken {
    shared_ptr<V4l2Device> device;
    int buffer_index = -1;
    ~V4l2FrameToken() {
        if (device && buffer_index >= 0) {
            device->queueBuffer(buffer_index);
            // 该缓冲已还给驱动，在途计数减一（初始 QBUF 不走这个路径）
            device->inflight.fetch_sub(1);
        }
    }
};

V4l2Backend::V4l2Backend(int buffer_count) : buffer_capacity(max(2, buffer_count)) {
    caps.backend = "v4l2";
    caps.note = "尚未打开设备";
}

V4l2Backend::~V4l2Backend() { close(); }

bool V4l2Backend::open(const CameraParams& open_params, string* error_message) {
    auto reject = [error_message](const string& reason) {
        if (error_message) *error_message = reason;
        return false;
    };

    close();   // 允许重复 open

    const string device_path =
        open_params.device.empty() ? string("/dev/video0") : open_params.device;

    auto new_device = make_shared<V4l2Device>();
    new_device->fd = ::open(device_path.c_str(), O_RDWR | O_NONBLOCK, 0);
    if (new_device->fd < 0) {
        return reject("打开 " + device_path + " 失败：" + strerror(errno));
    }
    const int fd = new_device->fd;

    // ---- 1. 查能力 ----
    v4l2_capability v4l2_caps{};
    if (xioctl(fd, VIDIOC_QUERYCAP, &v4l2_caps) < 0) {
        return reject("VIDIOC_QUERYCAP 失败：" + string(strerror(errno)));
    }
    if (v4l2_caps.capabilities & V4L2_CAP_VIDEO_CAPTURE_MPLANE) {
        new_device->use_mplane = true;
    } else if (v4l2_caps.capabilities & V4L2_CAP_VIDEO_CAPTURE) {
        new_device->use_mplane = false;
    } else {
        return reject(device_path + " 不是视频采集设备");
    }
    caps.note = string(reinterpret_cast<const char*>(v4l2_caps.card)) + " @ " +
                device_path +
                (new_device->use_mplane ? " (multiplanar)" : " (single-plane)");

    if (!probeCapability(fd, new_device->use_mplane, error_message)) return false;

    // ---- 2. 补齐默认值后校验 ----
    params = open_params;
    params.device = device_path;
    if (params.format == PixelFormat::kUnknown) {
        if (caps.formats.empty()) return reject("设备没有可用像素格式");
        params.format = caps.formats.front();
    }
    if (params.width == 0 || params.height == 0) {
        if (caps.resolutions.empty()) return reject("设备没有可枚举的分辨率");
        params.width = caps.resolutions.front().width;
        params.height = caps.resolutions.front().height;
    }
    if (params.fps <= 0) params.fps = caps.fps.empty() ? 30.0 : caps.fps.max;
    if (!validateParams(caps, params, error_message)) return false;

    // ---- 3. 设定格式 ----
    v4l2_format format{};
    format.type = new_device->bufferType();
    const uint32_t fourcc = toV4l2Format(params.format);
    if (fourcc == 0) return reject("该像素格式无法用 V4L2 表达");

    if (new_device->use_mplane) {
        format.fmt.pix_mp.width = params.width;
        format.fmt.pix_mp.height = params.height;
        format.fmt.pix_mp.pixelformat = fourcc;
        format.fmt.pix_mp.field = V4L2_FIELD_NONE;
        format.fmt.pix_mp.num_planes = 1;
    } else {
        format.fmt.pix.width = params.width;
        format.fmt.pix.height = params.height;
        format.fmt.pix.pixelformat = fourcc;
        format.fmt.pix.field = V4L2_FIELD_NONE;
    }
    if (xioctl(fd, VIDIOC_S_FMT, &format) < 0) {
        return reject("VIDIOC_S_FMT 失败：" + string(strerror(errno)));
    }

    // 驱动有权改动请求值，以它回来的为准
    const uint32_t negotiated_width =
        new_device->use_mplane ? format.fmt.pix_mp.width : format.fmt.pix.width;
    const uint32_t negotiated_height =
        new_device->use_mplane ? format.fmt.pix_mp.height : format.fmt.pix.height;
    const uint32_t negotiated_stride =
        (new_device->use_mplane ? format.fmt.pix_mp.plane_fmt[0].bytesperline
                                : format.fmt.pix.bytesperline);
    const uint32_t negotiated_fourcc =
        (new_device->use_mplane ? format.fmt.pix_mp.pixelformat
                                : format.fmt.pix.pixelformat);

    if (negotiated_width != params.width || negotiated_height != params.height) {
        PDI_LOGW("v4l2", "驱动把分辨率改成 %ux%u（请求 %ux%u），按驱动为准",
                 negotiated_width, negotiated_height, params.width, params.height);
    }
    if (negotiated_fourcc != fourcc) {
        return reject("驱动拒绝了像素格式 " + string(pixelFormatName(params.format)));
    }
    params.width = negotiated_width;
    params.height = negotiated_height;
    params.format = toPixelFormat(negotiated_fourcc);
    stride = negotiated_stride ? negotiated_stride : negotiated_width;

    // ---- 4. 申请缓冲 + mmap ----
    v4l2_requestbuffers request{};
    request.count = static_cast<uint32_t>(buffer_capacity);
    request.type = new_device->bufferType();
    request.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &request) < 0) {
        return reject("VIDIOC_REQBUFS 失败：" + string(strerror(errno)));
    }
    if (request.count < 2) return reject("驱动分配的缓冲数少于 2，无法工作");

    new_device->buffers.resize(request.count);
    for (uint32_t index = 0; index < request.count; ++index) {
        v4l2_buffer buffer{};
        v4l2_plane planes[1]{};
        buffer.type = new_device->bufferType();
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = index;
        if (new_device->use_mplane) {
            buffer.m.planes = planes;
            buffer.length = 1;
        }
        if (xioctl(fd, VIDIOC_QUERYBUF, &buffer) < 0) {
            return reject("VIDIOC_QUERYBUF 失败：" + string(strerror(errno)));
        }
        const size_t length = new_device->use_mplane ? planes[0].length : buffer.length;
        const off_t offset =
            new_device->use_mplane ? planes[0].m.mem_offset : buffer.m.offset;
        void* start = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, offset);
        if (start == MAP_FAILED) {
            return reject("mmap 失败：" + string(strerror(errno)));
        }
        new_device->buffers[index].start = start;
        new_device->buffers[index].length = length;
    }

    // 每个缓冲先还给驱动一次，否则 STREAMON 之后一帧也不会有
    for (uint32_t index = 0; index < request.count; ++index) {
        if (!new_device->queueBuffer(static_cast<int>(index))) {
            return reject("初始 QBUF 失败");
        }
    }
    // 初始入队属于「准备工作」，不是上层归还；计进去会让 released 从一开始就等于
    // 池大小，破坏「产出 == 归还」这一不变量。这里清零，只统计上层真正归还的次数。
    new_device->requeued.store(0);

    // ---- 5. 开始取流 ----
    uint32_t stream_type = new_device->bufferType();
    if (xioctl(fd, VIDIOC_STREAMON, &stream_type) < 0) {
        return reject("VIDIOC_STREAMON 失败：" + string(strerror(errno)));
    }
    new_device->streaming = true;

    applyControls(fd, params);

    device = new_device;
    opened = true;
    next_frame_id = 0;
    dequeued_count = 0;
    timeout_count = 0;

    const double expected_bytes = static_cast<double>(stride) * params.height *
                                  (params.format == PixelFormat::kNV12 ? 1.5 : 1.0);
    PDI_LOGI("v4l2", "open %s %ux%u %s stride=%u 缓冲=%u（每块约 %.2f MB）", device_path.c_str(),
             params.width, params.height, pixelFormatName(params.format), stride,
             request.count, expected_bytes / 1024.0 / 1024.0);

    if (new_device->buffers[0].length + 1 < static_cast<size_t>(expected_bytes)) {
        PDI_LOGW("v4l2", "缓冲长度 %zu 小于理论值 %.0f，可能驱动只吐单平面或做了对齐",
                 new_device->buffers[0].length, expected_bytes);
    }
    return true;
}

bool V4l2Backend::probeCapability(int fd, bool use_mplane, string* error_message) {
    const uint32_t type =
        use_mplane ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;

    caps.resolutions.clear();
    caps.formats.clear();

    v4l2_fmtdesc format_description{};
    format_description.type = type;
    for (format_description.index = 0; xioctl(fd, VIDIOC_ENUM_FMT, &format_description) == 0;
         ++format_description.index) {
        const uint32_t fourcc = format_description.pixelformat;
        const PixelFormat format = toPixelFormat(fourcc);
        if (format == PixelFormat::kUnknown) continue;
        if (find(caps.formats.begin(), caps.formats.end(), format) == caps.formats.end()) {
            caps.formats.push_back(format);
        }

        v4l2_frmsizeenum frame_size{};
        frame_size.pixel_format = fourcc;
        for (frame_size.index = 0; xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &frame_size) == 0;
             ++frame_size.index) {
            // 摄像头常见两种上报方式：
            //   DISCRETE —— 枚举出若干固定档位（1280x720 / 1920x1080 ...）
            //   STEPWISE —— 只报 [min,max] + 步长（OV13850 就是这种）
            // 后者不展开枚举，而是把上界与几个常用档位加进去，供界面下拉选择。
            if (frame_size.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
                const Resolution resolution{frame_size.discrete.width,
                                            frame_size.discrete.height};
                bool duplicated = false;
                for (const auto& existing : caps.resolutions) {
                    if (existing.width == resolution.width &&
                        existing.height == resolution.height) {
                        duplicated = true;
                        break;
                    }
                }
                if (!duplicated && caps.resolutions.size() < 32) {
                    caps.resolutions.push_back(resolution);
                }
                continue;
            }
            if (frame_size.type == V4L2_FRMSIZE_TYPE_STEPWISE ||
                frame_size.type == V4L2_FRMSIZE_TYPE_CONTINUOUS) {
                const uint32_t step_w = frame_size.stepwise.step_width;
                const uint32_t step_h = frame_size.stepwise.step_height;
                // 常用档位：能落在步长栅格上的才收
                const uint32_t preferred[][2] = {{640, 480},   {1280, 720},
                                                 {1280, 960},  {1600, 1200},
                                                 {1920, 1080}, {1920, 1440},
                                                 {2112, 1568}, {2592, 1944}};
                for (const auto& candidate : preferred) {
                    const uint32_t candidate_w = candidate[0];
                    const uint32_t candidate_h = candidate[1];
                    if (candidate_w < frame_size.stepwise.min_width ||
                        candidate_w > frame_size.stepwise.max_width ||
                        candidate_h < frame_size.stepwise.min_height ||
                        candidate_h > frame_size.stepwise.max_height) {
                        continue;
                    }
                    if (step_w > 1 && (candidate_w % step_w) != 0) continue;
                    if (step_h > 1 && (candidate_h % step_h) != 0) continue;
                    bool duplicated = false;
                    for (const auto& existing : caps.resolutions) {
                        if (existing.width == candidate_w &&
                            existing.height == candidate_h) {
                            duplicated = true;
                            break;
                        }
                    }
                    if (!duplicated && caps.resolutions.size() < 32) {
                        caps.resolutions.push_back({candidate_w, candidate_h});
                    }
                }
                // 上界一定可用，作为兜底档位
                const Resolution upper{frame_size.stepwise.max_width,
                                       frame_size.stepwise.max_height};
                bool upper_duplicated = false;
                for (const auto& existing : caps.resolutions) {
                    if (existing.width == upper.width && existing.height == upper.height) {
                        upper_duplicated = true;
                        break;
                    }
                }
                if (!upper_duplicated && caps.resolutions.size() < 32) {
                    caps.resolutions.push_back(upper);
                }
                // 步进式只有一个条目，继续问下去只会重复，直接结束
                break;
            }
            break;
        }
    }

    if (caps.formats.empty()) {
        if (error_message) *error_message = "设备未报告任何可识别的像素格式";
        return false;
    }

    // 帧率范围：拿第一个格式 + 第一个分辨率去枚举帧间隔，取 min/max
    if (!caps.resolutions.empty()) {
        v4l2_frmivalenum interval{};
        interval.pixel_format = toV4l2Format(caps.formats.front());
        interval.width = caps.resolutions.front().width;
        interval.height = caps.resolutions.front().height;
        double minimum = 0;
        double maximum = 0;
        if (interval.pixel_format != 0) {
            for (interval.index = 0;
                 xioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index) {
                if (interval.type != V4L2_FRMIVAL_TYPE_DISCRETE) break;
                if (interval.discrete.numerator == 0) continue;
                const double fps = static_cast<double>(interval.discrete.denominator) /
                                   static_cast<double>(interval.discrete.numerator);
                if (minimum == 0 || fps < minimum) minimum = fps;
                if (fps > maximum) maximum = fps;
            }
        }
        caps.fps = {minimum, maximum, 0.0};
    }

    // 曝光 / 增益：单位由后端原生定义，这里就是「行」和「倍数」
    v4l2_queryctrl query{};
    query.id = V4L2_CID_EXPOSURE;
    if (xioctl(fd, VIDIOC_QUERYCTRL, &query) == 0 && !(query.flags & V4L2_CTRL_FLAG_DISABLED)) {
        caps.exposure = {static_cast<double>(query.minimum),
                         static_cast<double>(query.maximum),
                         static_cast<double>(query.step)};
        caps.exposure_unit = "行";
    }
    query = v4l2_queryctrl{};
    query.id = V4L2_CID_GAIN;
    if (xioctl(fd, VIDIOC_QUERYCTRL, &query) == 0 && !(query.flags & V4L2_CTRL_FLAG_DISABLED)) {
        caps.gain = {static_cast<double>(query.minimum), static_cast<double>(query.maximum),
                     static_cast<double>(query.step)};
        caps.gain_unit = "倍数";
    }

    caps.supports_hw_trigger = false;   // OV13850 走 CSI，没有相机侧 IO 触发
    caps.supports_roi = false;
    return true;
}

void V4l2Backend::applyControls(int fd, const CameraParams& open_params) {
    auto setControl = [fd](uint32_t id, double value, const char* label) {
        if (value <= 0) return;
        v4l2_control control{};
        control.id = id;
        control.value = static_cast<int32_t>(value);
        if (xioctl(fd, VIDIOC_S_CTRL, &control) < 0) {
            PDI_LOGW("v4l2", "设置%s %.0f 失败：%s", label, value, strerror(errno));
        } else {
            PDI_LOGI("v4l2", "设置%s=%d", label, control.value);
        }
    };
    setControl(V4L2_CID_EXPOSURE, open_params.exposure, "曝光");
    setControl(V4L2_CID_GAIN, open_params.gain, "增益");

    // 翻转：模组倒装（IMX415 就会，OV13850 视具体模组而定）时开这个，
    // 由 sensor 自己出正像，上层不需要再 memcpy 一遍
    auto setFlip = [fd](uint32_t id, bool enabled, const char* label) {
        v4l2_control control{};
        control.id = id;
        control.value = enabled ? 1 : 0;
        if (xioctl(fd, VIDIOC_S_CTRL, &control) < 0) {
            PDI_LOGW("v4l2", "设置%s %s 失败：%s（该驱动可能未暴露此控制项）", label,
                     enabled ? "开" : "关", strerror(errno));
        } else if (enabled) {
            PDI_LOGI("v4l2", "已开启%s", label);
        }
    };
    setFlip(V4L2_CID_HFLIP, open_params.flip_horizontal, "水平翻转");
    setFlip(V4L2_CID_VFLIP, open_params.flip_vertical, "垂直翻转");
}

bool V4l2Backend::getFrame(Frame& out, int timeout_ms) {
    if (!opened || !device) return false;
    const int fd = device->fd;

    pollfd descriptor{};
    descriptor.fd = fd;
    descriptor.events = POLLIN;
    const int ready = poll(&descriptor, 1, timeout_ms);
    if (ready <= 0) {
        timeout_count.fetch_add(1);
        return false;
    }

    v4l2_buffer buffer{};
    v4l2_plane planes[1]{};
    buffer.type = device->bufferType();
    buffer.memory = V4L2_MEMORY_MMAP;
    if (device->use_mplane) {
        buffer.m.planes = planes;
        buffer.length = 1;
    }
    if (xioctl(fd, VIDIOC_DQBUF, &buffer) < 0) {
        if (errno != EAGAIN) {
            PDI_LOGE("v4l2", "DQBUF 失败：%s", strerror(errno));
        }
        return false;
    }
    if (buffer.index >= device->buffers.size()) return false;

    auto token = make_shared<V4l2FrameToken>();
    token->device = device;
    token->buffer_index = static_cast<int>(buffer.index);

    out.data = static_cast<uint8_t*>(device->buffers[buffer.index].start);
    out.width = params.width;
    out.height = params.height;
    out.stride = stride;
    out.format = params.format;
    out.timestamp_ns = (buffer.timestamp.tv_sec != 0 || buffer.timestamp.tv_usec != 0)
                           ? timevalToNs(buffer.timestamp)
                           : currentTimeNs();
    out.frame_id = next_frame_id++;
    out.owner = token;   // 这块缓冲的归还由令牌负责

    // 在途帧计数（含 peak），供回归用例断言「同时借出不超过池大小」
    const int now_inflight = device->inflight.fetch_add(1) + 1;
    int observed_peak = device->peak_inflight.load();
    while (now_inflight > observed_peak &&
           !device->peak_inflight.compare_exchange_weak(observed_peak, now_inflight)) {
        // 竞争失败时 observed_peak 已被刷新，循环重试
    }

    dequeued_count.fetch_add(1);
    return true;
}

void V4l2Backend::close() {
    opened = false;
    // device 是 shared_ptr：若还有帧没归还，真正的 shutdown 会等最后一个令牌析构
    device.reset();
}

CameraStats V4l2Backend::stats() const {
    CameraStats result;
    result.produced = dequeued_count.load();
    result.timeouts = timeout_count.load();
    if (device) {
        result.released = device->requeued.load();
        result.starved = device->queue_failures.load();
        result.pool_size = device->buffers.size();
        result.peak_inflight = device->peak_inflight.load();
    }
    return result;
}

}  // namespace pdi
