#include "capture/mock_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "common/log.hpp"

using namespace std;
using namespace std::chrono;

namespace pdi {
namespace {

int64_t currentTimeNs() {
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

void waitUntil(int64_t deadline) {
    const int64_t now = currentTimeNs();
    if (deadline > now) {
        this_thread::sleep_for(nanoseconds(deadline - now));
    }
}

}  // namespace

void MockPool::releaseSlot(int slot_index) {
    lock_guard<mutex> guard(pool_mutex);
    if (slot_index < 0 || slot_index >= static_cast<int>(slots.size())) return;
    slots[static_cast<size_t>(slot_index)].in_use = false;
    --inflight_count;
    ++released_count;
}

MockSlotToken::~MockSlotToken() {
    if (pool && slot_index >= 0) pool->releaseSlot(slot_index);
}

MockCameraSource::MockCameraSource(int pool_size) : pool(make_shared<MockPool>()) {
    const int buffer_count = max(2, pool_size);
    pool->slots.resize(static_cast<size_t>(buffer_count));

    caps.backend = "mock";
    caps.resolutions = {{640, 480}, {1280, 720}, {1920, 1080}};
    caps.formats = {PixelFormat::kGRAY8, PixelFormat::kNV12, PixelFormat::kBGR888};
    caps.fps = {1.0, 60.0, 1.0};
    caps.exposure = {1.0, 10000.0, 1.0};
    caps.exposure_unit = "行";
    caps.gain = {1.0, 16.0, 0.1};
    caps.gain_unit = "倍数";
    caps.supports_hw_trigger = false;
    caps.supports_roi = false;
    caps.note = "合成测试帧，仅用于无相机调试";
}

MockCameraSource::~MockCameraSource() { close(); }

bool MockCameraSource::open(const CameraParams& open_params, string* error_message) {
    if (!validateParams(caps, open_params, error_message)) return false;

    params = open_params;
    switch (params.format) {
        case PixelFormat::kGRAY8:
        case PixelFormat::kNV12: stride = params.width; break;
        case PixelFormat::kBGR888: stride = params.width * 3; break;
        default:
            if (error_message) *error_message = "mock 后端不支持的像素格式";
            return false;
    }
    frame_size = static_cast<size_t>(stride) * params.height;

    {
        lock_guard<mutex> guard(pool->pool_mutex);
        for (auto& slot : pool->slots) {
            slot.bytes.assign(frame_size, 0);
            slot.in_use = false;
        }
        pool->inflight_count = 0;
        pool->peak_inflight_count = 0;
        pool->released_count = 0;
        pool->starved_count = 0;
    }

    opened = true;
    next_deadline = 0;
    next_frame_id = 0;
    produced_count = 0;

    PDI_LOGI("mock", "open %ux%u %s stride=%u framesize=%.2fMB pool=%zu", params.width,
             params.height, pixelFormatName(params.format), stride,
             frame_size / 1024.0 / 1024.0, pool->slots.size());
    return true;
}

bool MockCameraSource::fillPattern(int slot_index, uint64_t frame_id) {
    auto& buffer = pool->slots[static_cast<size_t>(slot_index)].bytes;
    if (buffer.size() < frame_size) return false;

    const uint32_t column_count = max<uint32_t>(1, params.width);
    const uint32_t row_count = params.height;
    const uint32_t shift = static_cast<uint32_t>(frame_id * 4);
    const uint32_t band_width = max<uint32_t>(1, column_count / 16);

    // 灰阶渐变 + 一条随帧号横向移动的亮带：用来肉眼确认「拿到的是不是新帧」
    if (params.format == PixelFormat::kGRAY8 || params.format == PixelFormat::kNV12) {
        for (uint32_t row = 0; row < row_count; ++row) {
            uint8_t* row_data = buffer.data() + static_cast<size_t>(row) * stride;
            const uint32_t base = (row * 3) & 0xFF;
            for (uint32_t column = 0; column < column_count; ++column) {
                const uint32_t position = (column + shift) % column_count;
                row_data[column] =
                    static_cast<uint8_t>((base + (position < band_width ? 180 : 40)) & 0xFF);
            }
        }
        if (params.format == PixelFormat::kNV12) {
            // UV 平面填中性 128，避免下游当彩色帧解析时出现诡异色斑
            uint8_t* uv_plane =
                buffer.data() + static_cast<size_t>(stride) * row_count;
            memset(uv_plane, 128, frame_size - static_cast<size_t>(stride) * row_count);
        }
    } else {  // BGR888
        for (uint32_t row = 0; row < row_count; ++row) {
            uint8_t* row_data = buffer.data() + static_cast<size_t>(row) * stride;
            for (uint32_t column = 0; column < column_count; ++column) {
                const uint32_t position = (column + shift) % column_count;
                const uint8_t value = static_cast<uint8_t>((row * 3) & 0xFF);
                row_data[column * 3 + 0] = (position < band_width) ? 60 : value;
                row_data[column * 3 + 1] = value;
                row_data[column * 3 + 2] = (position < band_width) ? 200 : 90;
            }
        }
    }
    return true;
}

bool MockCameraSource::getFrame(Frame& out, int timeout_ms) {
    if (!opened || params.fps <= 0.0) return false;

    const int64_t frame_period = static_cast<int64_t>(1e9 / params.fps);
    const int64_t now = currentTimeNs();
    if (next_deadline == 0) next_deadline = now;

    // 下一帧还没到，且超出本次调用的等待预算 → 视为超时
    if (next_deadline - now > static_cast<int64_t>(timeout_ms) * 1000000LL) {
        return false;
    }
    waitUntil(next_deadline);
    next_deadline += frame_period;

    // 借一块空闲缓冲（对应真实驱动的 DQBUF）
    int slot_index = -1;
    {
        lock_guard<mutex> guard(pool->pool_mutex);
        for (size_t index = 0; index < pool->slots.size(); ++index) {
            if (!pool->slots[index].in_use) {
                pool->slots[index].in_use = true;
                slot_index = static_cast<int>(index);
                ++pool->inflight_count;
                pool->peak_inflight_count =
                    max(pool->peak_inflight_count, pool->inflight_count);
                break;
            }
        }
        if (slot_index < 0) {
            ++pool->starved_count;   // 一个空闲缓冲都没有 = 驱动那边拿不到新帧
            return false;
        }
    }

    const uint64_t current_frame_id = next_frame_id++;

    auto ownership = make_shared<MockSlotToken>();
    ownership->pool = pool;
    ownership->slot_index = slot_index;

    out.data = pool->slots[static_cast<size_t>(slot_index)].bytes.data();
    out.width = params.width;
    out.height = params.height;
    out.stride = stride;
    out.format = params.format;
    out.timestamp_ns = currentTimeNs();
    out.frame_id = current_frame_id;
    out.owner = ownership;   // 归还由这个令牌负责

    if (!fillPattern(slot_index, current_frame_id)) {
        out.reset();   // 填充失败也必须归还，否则这块缓冲永远回不到池里
        return false;
    }

    ++produced_count;
    return true;
}

void MockCameraSource::close() {
    if (!opened) return;
    opened = false;
    lock_guard<mutex> guard(pool->pool_mutex);
    PDI_LOGI("mock", "close: produced=%llu released=%llu starved=%llu peak_inflight=%d",
             static_cast<unsigned long long>(produced_count),
             static_cast<unsigned long long>(pool->released_count),
             static_cast<unsigned long long>(pool->starved_count),
             pool->peak_inflight_count);
}

MockCameraSource::Stats MockCameraSource::stats() const {
    lock_guard<mutex> guard(pool->pool_mutex);
    Stats result;
    result.produced = produced_count;
    result.released = pool->released_count;
    result.starved = pool->starved_count;
    result.peak_inflight = pool->peak_inflight_count;
    result.pool_size = pool->slots.size();
    return result;
}

}  // namespace pdi
