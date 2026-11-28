#include "capture/mock_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "common/log.hpp"

namespace pdi {
namespace {

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void sleepUntil(int64_t deadline_ns) {
    const int64_t now = nowNs();
    if (deadline_ns > now) {
        std::this_thread::sleep_for(std::chrono::nanoseconds(deadline_ns - now));
    }
}

}  // namespace

void MockPool::releaseSlot(int idx) {
    std::lock_guard<std::mutex> lock(m);
    if (idx < 0 || idx >= static_cast<int>(slots.size())) return;
    slots[static_cast<std::size_t>(idx)].busy = false;
    --inflight;
    ++released;
}

MockSlotToken::~MockSlotToken() {
    if (pool && idx >= 0) pool->releaseSlot(idx);
}

MockCameraSource::MockCameraSource(int pool_size) : pool_(std::make_shared<MockPool>()) {
    const int n = std::max(2, pool_size);
    pool_->slots.resize(static_cast<std::size_t>(n));

    cap_.backend = "mock";
    cap_.resolutions = {{640, 480}, {1280, 720}, {1920, 1080}};
    cap_.formats = {PixelFormat::kGRAY8, PixelFormat::kNV12, PixelFormat::kBGR888};
    cap_.fps = {1.0, 60.0, 1.0};
    cap_.exposure = {1.0, 10000.0, 1.0};
    cap_.exposure_unit = "行";
    cap_.gain = {1.0, 16.0, 0.1};
    cap_.gain_unit = "倍数";
    cap_.supports_hw_trigger = false;
    cap_.supports_roi = false;
    cap_.note = "合成测试帧，仅用于无相机调试";
}

MockCameraSource::~MockCameraSource() { close(); }

bool MockCameraSource::open(const CameraParams& params, std::string* err) {
    if (!validateParams(cap_, params, err)) return false;

    params_ = params;
    switch (params.format) {
        case PixelFormat::kGRAY8:
        case PixelFormat::kNV12: stride_ = params.width; break;
        case PixelFormat::kBGR888: stride_ = params.width * 3; break;
        default:
            if (err) *err = "mock 后端不支持的像素格式";
            return false;
    }
    frame_size_ = static_cast<std::size_t>(stride_) * params.height;

    {
        std::lock_guard<std::mutex> lock(pool_->m);
        for (auto& s : pool_->slots) {
            s.bytes.assign(frame_size_, 0);
            s.busy = false;
        }
        pool_->inflight = 0;
        pool_->peak_inflight = 0;
        pool_->released = 0;
        pool_->starved = 0;
    }

    opened_ = true;
    next_deadline_ns_ = 0;
    next_frame_id_ = 0;
    produced_ = 0;

    PDI_LOGI("mock", "open %ux%u %s stride=%u framesize=%.2fMB pool=%zu", params.width,
             params.height, to_string(params.format), stride_,
             frame_size_ / 1024.0 / 1024.0, pool_->slots.size());
    return true;
}

bool MockCameraSource::fillPattern(int idx, uint64_t frame_id) {
    auto& slot = pool_->slots[static_cast<std::size_t>(idx)];
    auto& buf = slot.bytes;
    if (buf.size() < frame_size_) return false;

    const uint32_t w = params_.width;
    const uint32_t h = params_.height;
    const uint32_t shift = static_cast<uint32_t>(frame_id * 4);

    if (params_.format == PixelFormat::kGRAY8 || params_.format == PixelFormat::kNV12) {
        // 灰阶渐变 + 一条随帧号移动的亮带（拿来验证「看到的是不是新帧」）
        for (uint32_t y = 0; y < h; ++y) {
            uint8_t* row = buf.data() + static_cast<std::size_t>(y) * stride_;
            const uint32_t base = (y * 3) & 0xFF;
            for (uint32_t x = 0; x < w; ++x) {
                const uint32_t band = (x + shift) % (w ? w : 1);
                const uint8_t v = static_cast<uint8_t>(
                    (base + (band < w / 16 ? 180 : 40)) & 0xFF);
                row[x] = v;
            }
        }
        if (params_.format == PixelFormat::kNV12) {
            // UV 平面填中性 128，避免下游当彩色帧解析时出现诡异色斑
            uint8_t* uv = buf.data() + static_cast<std::size_t>(stride_) * h;
            std::memset(uv, 128, frame_size_ - static_cast<std::size_t>(stride_) * h);
        }
    } else {  // BGR888
        for (uint32_t y = 0; y < h; ++y) {
            uint8_t* row = buf.data() + static_cast<std::size_t>(y) * stride_;
            for (uint32_t x = 0; x < w; ++x) {
                const uint32_t band = (x + shift) % (w ? w : 1);
                const uint8_t v = static_cast<uint8_t>(((y * 3) & 0xFF));
                row[x * 3 + 0] = (band < w / 16) ? 60 : v;
                row[x * 3 + 1] = v;
                row[x * 3 + 2] = (band < w / 16) ? 200 : 90;
            }
        }
    }
    return true;
}

bool MockCameraSource::getFrame(Frame& out, int timeout_ms) {
    if (!opened_) return false;
    if (params_.fps <= 0.0) return false;

    const int64_t period_ns = static_cast<int64_t>(1e9 / params_.fps);
    const int64_t now = nowNs();
    if (next_deadline_ns_ == 0) next_deadline_ns_ = now;

    // 下一帧还没到，且超出本次调用的等待预算 → 视为超时
    if (next_deadline_ns_ - now > static_cast<int64_t>(timeout_ms) * 1000000LL) {
        return false;
    }
    sleepUntil(next_deadline_ns_);
    next_deadline_ns_ += period_ns;

    int idx = -1;
    {
        std::lock_guard<std::mutex> lock(pool_->m);
        for (std::size_t i = 0; i < pool_->slots.size(); ++i) {
            if (!pool_->slots[i].busy) {
                pool_->slots[i].busy = true;
                idx = static_cast<int>(i);
                ++pool_->inflight;
                pool_->peak_inflight = std::max(pool_->peak_inflight, pool_->inflight);
                break;
            }
        }
        if (idx < 0) {
            ++pool_->starved;
            return false;
        }
    }

    const uint64_t frame_id = next_frame_id_++;

    auto token = std::make_shared<MockSlotToken>();
    token->pool = pool_;
    token->idx = idx;

    out.data = pool_->slots[static_cast<std::size_t>(idx)].bytes.data();
    out.width = params_.width;
    out.height = params_.height;
    out.stride = stride_;
    out.format = params_.format;
    out.timestamp_ns = nowNs();
    out.frame_id = frame_id;
    out.owner = token;   // 归还有 token 负责

    if (!fillPattern(idx, frame_id)) {
        out.reset();  // 填充失败也必须归还，否则这块缓冲永远回不到池里
        return false;
    }

    ++produced_;
    return true;
}

void MockCameraSource::close() {
    if (!opened_) return;
    opened_ = false;
    PDI_LOGI("mock", "close: produced=%llu released=%llu starved=%llu peak_inflight=%d",
             static_cast<unsigned long long>(produced_),
             static_cast<unsigned long long>(pool_->released),
             static_cast<unsigned long long>(pool_->starved), pool_->peak_inflight);
}

MockCameraSource::Stats MockCameraSource::stats() const {
    std::lock_guard<std::mutex> lock(pool_->m);
    Stats s;
    s.produced = produced_;
    s.released = pool_->released;
    s.starved = pool_->starved;
    s.peak_inflight = pool_->peak_inflight;
    s.pool_size = pool_->slots.size();
    return s;
}

}  // namespace pdi
