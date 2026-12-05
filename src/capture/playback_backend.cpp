#include "capture/playback_backend.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "common/log.hpp"

using namespace std;

namespace pdi {

namespace {

int64_t nowNs() {
    return chrono::duration_cast<chrono::nanoseconds>(
               chrono::steady_clock::now().time_since_epoch())
        .count();
}

void sleepUntil(int64_t deadline_ns) {
    const int64_t remaining = deadline_ns - nowNs();
    if (remaining <= 0) return;
    this_thread::sleep_for(chrono::nanoseconds(remaining));
}

// 文件后缀小写化，便于不区分大小写匹配
string lowerExtension(const filesystem::path& path) {
    string extension = path.extension().string();
    for (auto& ch : extension) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return extension;
}

// PGM 头里的一个「单词」：跳过空白与 # 注释行
bool readPgmToken(FILE* file, string* token) {
    token->clear();
    int ch = 0;
    // 跳过空白与注释
    while ((ch = fgetc(file)) != EOF) {
        if (ch == '#') {
            while ((ch = fgetc(file)) != EOF && ch != '\n') {
                // 丢弃注释行
            }
            continue;
        }
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') break;
    }
    if (ch == EOF) return false;
    while (ch != EOF && ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
        token->push_back(static_cast<char>(ch));
        ch = fgetc(file);
    }
    return !token->empty();
}

}  // namespace

// ---------------------------------------------------------------- 缓冲池

void PlaybackPool::releaseSlot(int slot_index) {
    if (slot_index < 0 || static_cast<size_t>(slot_index) >= slots.size()) return;
    lock_guard<mutex> guard(pool_mutex);
    if (!slots[static_cast<size_t>(slot_index)].in_use) {
        ++starved_count;   // 重复归还属于上层 bug，记一笔便于发现
        return;
    }
    slots[static_cast<size_t>(slot_index)].in_use = false;
    ++released_count;
    --inflight_count;
}

PlaybackSlotToken::~PlaybackSlotToken() {
    if (pool && slot_index >= 0) pool->releaseSlot(slot_index);
}

// ---------------------------------------------------------------- 生命周期

PlaybackCameraSource::PlaybackCameraSource(string source, int pool_size)
    : source_path(std::move(source)), pool(make_shared<PlaybackPool>()) {
    const int slot_count = max(2, pool_size);
    pool->slots.resize(static_cast<size_t>(slot_count));
    caps.backend = "playback";
    caps.note = "尚未打开素材";
}

PlaybackCameraSource::~PlaybackCameraSource() { close(); }

bool PlaybackCameraSource::scanSource(string* error_message) {
    auto reject = [error_message](const string& reason) {
        if (error_message) *error_message = reason;
        return false;
    };

    namespace fs = std::filesystem;
    error_code code;
    if (!fs::exists(source_path, code)) {
        return reject("回放素材不存在：" + source_path);
    }

    // 收集候选文件：目录则扫描，单文件则直接用
    vector<fs::path> candidates;
    if (fs::is_directory(source_path, code)) {
        for (const auto& entry : fs::directory_iterator(source_path, code)) {
            if (!entry.is_regular_file()) continue;
            const string extension = lowerExtension(entry.path());
            if (extension == ".pgm" || extension == ".nv12" || extension == ".yuv") {
                candidates.push_back(entry.path());
            }
        }
        // 按文件名排序：保证回放顺序确定，同一批素材两次跑结果一致
        sort(candidates.begin(), candidates.end());
    } else {
        candidates.push_back(fs::path(source_path));
    }

    if (candidates.empty()) {
        return reject("回放素材目录里没有 .pgm / .nv12 / .yuv 文件：" + source_path);
    }

    frames.clear();
    frames.reserve(candidates.size());
    for (const auto& path : candidates) {
        Clip clip;
        clip.path = path.string();
        if (lowerExtension(path) == ".pgm") {
            if (!loadPgmHeader(clip.path, &clip, error_message)) return false;
        } else {
            if (!loadYuvClip(clip.path, &clip)) {
                return reject("裸 YUV 帧文件大小与 " + to_string(params.width) + "x" +
                              to_string(params.height) + " " +
                              pixelFormatName(params.format) + " 不符：" + clip.path +
                              "（需要 --size 与 --format 指明素材规格）");
            }
        }
        // 所有素材必须是同一规格，否则同一条链路里帧会「变形」
        if (!frames.empty()) {
            const Clip& first = frames.front();
            if (first.width != clip.width || first.height != clip.height ||
                first.format != clip.format) {
                return reject("回放素材规格不一致：" + first.path + " 是 " +
                              to_string(first.width) + "x" + to_string(first.height) + " " +
                              pixelFormatName(first.format) + "，而 " + clip.path + " 是 " +
                              to_string(clip.width) + "x" + to_string(clip.height) + " " +
                              pixelFormatName(clip.format));
            }
        }
        frames.push_back(std::move(clip));
    }
    return true;
}

bool PlaybackCameraSource::loadPgmHeader(const string& path, Clip* clip,
                                         string* error_message) {
    auto reject = [error_message](const string& reason) {
        if (error_message) *error_message = reason;
        return false;
    };

    FILE* file = fopen(path.c_str(), "rb");
    if (!file) return reject("无法读取 " + path);

    string magic;
    string width_text;
    string height_text;
    string maxval_text;
    const bool header_ok = readPgmToken(file, &magic) && readPgmToken(file, &width_text) &&
                           readPgmToken(file, &height_text) &&
                           readPgmToken(file, &maxval_text);
    fclose(file);

    if (!header_ok) return reject("PGM 头不完整：" + path);
    // 只支持 P5（二进制）。P2 是 ASCII 像素数据，按字节 fread 会得到乱码，
    // 与其静默出错不如直接拒绝，提示用户转换格式。
    if (magic != "P5") {
        return reject("只支持 P5（二进制）PGM，当前是 " + magic + "：" + path +
                      "；可用 ImageMagick 转换：magick in.pgm -compress none PNM:out.pgm");
    }

    const unsigned long width = stoul(width_text);
    const unsigned long height = stoul(height_text);
    const unsigned long maxval = stoul(maxval_text);
    if (width == 0 || height == 0) return reject("PGM 尺寸非法：" + path);
    if (maxval > 255) {
        return reject("只支持 8 位 PGM（maxval 255），当前 maxval=" + maxval_text + "：" + path);
    }

    clip->width = static_cast<uint32_t>(width);
    clip->height = static_cast<uint32_t>(height);
    clip->format = PixelFormat::kGRAY8;
    clip->bytes = width * height;
    return true;
}

bool PlaybackCameraSource::loadYuvClip(const string& path, Clip* clip) {
    namespace fs = std::filesystem;
    error_code code;
    const auto size = fs::file_size(path, code);
    if (code) return false;

    // 裸帧没有头部，尺寸由命令行指定；用文件大小反查，能发现「--size 写错」
    const PixelFormat guess = (params.format == PixelFormat::kUnknown)
                                  ? PixelFormat::kNV12
                                  : params.format;
    const size_t expected = frameBytes(guess, params.width, params.height);
    if (expected == 0 || size != expected) return false;

    clip->width = params.width;
    clip->height = params.height;
    clip->format = guess;
    clip->bytes = expected;
    return true;
}

bool PlaybackCameraSource::loadFrameInto(int slot_index, const Clip& clip, uint64_t) {
    auto& bytes = pool->slots[static_cast<size_t>(slot_index)].bytes;
    if (bytes.size() < clip.bytes) bytes.resize(clip.bytes);

    FILE* file = fopen(clip.path.c_str(), "rb");
    if (!file) {
        PDI_LOGE("playback", "打开素材失败：%s", clip.path.c_str());
        return false;
    }

    if (clip.format == PixelFormat::kGRAY8 && lowerExtension(clip.path) == ".pgm") {
        // P5 的像素数据紧跟在 maxval 之后，可能只隔一个空白字符（也可能有注释）。
        // 用同样的 token 解析器跳过头部，保证数据起点准确。
        string token;
        bool ok = readPgmToken(file, &token) && readPgmToken(file, &token) &&
                  readPgmToken(file, &token) && readPgmToken(file, &token);
        if (!ok) {
            fclose(file);
            return false;
        }
    }

    const size_t read = fread(bytes.data(), 1, clip.bytes, file);
    fclose(file);
    if (read != clip.bytes) {
        PDI_LOGE("playback", "素材字节数不足（读到 %zu / 期望 %zu）：%s", read, clip.bytes,
                 clip.path.c_str());
        return false;
    }
    return true;
}

void PlaybackCameraSource::buildCapability() {
    caps.resolutions.clear();
    caps.formats.clear();
    if (frames.empty()) return;

    // 从素材本身推导能力：这样 --size 写错会在 validateParams 里被拦住
    for (const auto& clip : frames) {
        const Resolution resolution{clip.width, clip.height};
        const bool seen = any_of(caps.resolutions.begin(), caps.resolutions.end(),
                                 [&resolution](const Resolution& item) {
                                     return item.width == resolution.width &&
                                            item.height == resolution.height;
                                 });
        if (!seen) caps.resolutions.push_back(resolution);
        if (find(caps.formats.begin(), caps.formats.end(), clip.format) == caps.formats.end()) {
            caps.formats.push_back(clip.format);
        }
    }

    // 回放按「虚拟帧率」出帧，范围给宽一点，避免 --fps 被无谓拒绝
    caps.fps = {1.0, 240.0, 1.0};
    caps.exposure = {0.0, 0.0, 0.0};
    caps.gain = {0.0, 0.0, 0.0};
    caps.exposure_unit = "无";
    caps.gain_unit = "无";
    caps.supports_hw_trigger = false;
    caps.supports_roi = false;
    caps.note = "离线回放 " + to_string(frames.size()) + " 帧";
}

bool PlaybackCameraSource::open(const CameraParams& open_params, string* error_message) {
    auto reject = [error_message](const string& reason) {
        if (error_message) *error_message = reason;
        return false;
    };

    close();
    params = open_params;

    if (!scanSource(error_message)) return false;

    // 素材规格已知，补全 params（用户没写 --size 时按素材实际尺寸走）
    const Clip& first = frames.front();
    params.width = first.width;
    params.height = first.height;
    params.format = first.format;
    if (params.fps <= 0.0) params.fps = 30.0;

    buildCapability();
    string validation_error;
    if (!validateParams(caps, params, &validation_error)) {
        return reject(validation_error + "（回放素材实际规格）");
    }

    stride = params.width;   // 回放素材是紧凑排列的，没有行填充

    // 缓冲按最大帧分配一次，避免逐帧 realloc
    for (auto& slot : pool->slots) {
        slot.bytes.resize(first.bytes);
        slot.in_use = false;
    }
    {
        lock_guard<mutex> guard(pool->pool_mutex);
        pool->released_count = 0;
        pool->starved_count = 0;
        pool->inflight_count = 0;
        pool->peak_inflight_count = 0;
    }

    cursor_position = 0;
    next_frame_id = 0;
    next_deadline = 0;
    produced_count = 0;
    opened = true;

    PDI_LOGI("playback", "open %s %ux%u %s 素材=%zu 帧 pool=%zu", source_path.c_str(),
             params.width, params.height, pixelFormatName(params.format), frames.size(),
             pool->slots.size());
    return true;
}

bool PlaybackCameraSource::getFrame(Frame& out, int timeout_ms) {
    if (!opened || frames.empty()) return false;

    const double fps = params.fps > 0.0 ? params.fps : 30.0;
    const int64_t frame_period = static_cast<int64_t>(1e9 / fps);
    const int64_t now = nowNs();
    if (next_deadline == 0) next_deadline = now;
    if (next_deadline - now > static_cast<int64_t>(timeout_ms) * 1000000LL) return false;
    sleepUntil(next_deadline);
    next_deadline += frame_period;

    // 借一块空闲缓冲（语义与真实后端的 DQBUF 一致）
    int slot_index = -1;
    {
        lock_guard<mutex> guard(pool->pool_mutex);
        for (size_t index = 0; index < pool->slots.size(); ++index) {
            if (!pool->slots[index].in_use) {
                pool->slots[index].in_use = true;
                slot_index = static_cast<int>(index);
                ++pool->inflight_count;
                pool->peak_inflight_count = max(pool->peak_inflight_count, pool->inflight_count);
                break;
            }
        }
        if (slot_index < 0) {
            ++pool->starved_count;
            return false;
        }
    }

    const Clip& clip = frames[cursor_position];
    const uint64_t current_frame_id = next_frame_id++;

    auto ownership = make_shared<PlaybackSlotToken>();
    ownership->pool = pool;
    ownership->slot_index = slot_index;

    out.data = pool->slots[static_cast<size_t>(slot_index)].bytes.data();
    out.width = clip.width;
    out.height = clip.height;
    out.stride = stride;
    out.format = clip.format;
    out.timestamp_ns = nowNs();
    out.frame_id = current_frame_id;
    out.owner = ownership;

    if (!loadFrameInto(slot_index, clip, current_frame_id)) {
        out.reset();   // 读失败也要归还，否则缓冲永远回不到池里
        return false;
    }

    // 推进游标：循环播放时回到开头，否则停在末帧（再由上层决定停）
    ++produced_count;
    ++cursor_position;
    if (cursor_position >= frames.size()) {
        cursor_position = loop ? 0 : frames.size() - 1;
        if (!loop) return true;   // 最后一帧仍然正常返回
    }
    return true;
}

void PlaybackCameraSource::close() {
    opened = false;
    frames.clear();
    cursor_position = 0;
}

CameraStats PlaybackCameraSource::stats() const {
    CameraStats result;
    {
        lock_guard<mutex> guard(pool->pool_mutex);
        result.released = pool->released_count;
        result.starved = pool->starved_count;
        result.peak_inflight = pool->peak_inflight_count;
        result.pool_size = pool->slots.size();
    }
    result.produced = produced_count;
    result.timeouts = 0;
    return result;
}

}  // namespace pdi