// 阶段 0 冒烟测试程序：验证 HAL 契约、帧所有权、有界队列
//
//   1. 打印后端能力（后续界面下拉框与配置校验都吃这份数据）
//   2. 所有权自测：复制 Frame 不拷贝像素、不提前归还；最后一个引用释放才归还
//   3. 流水线自测：生产者取帧 → 有界队列 → 消费者；断言「产出帧数 == 归还帧数」
//
// 用法：pdi_app [--frames 120] [--fps 30] [--size 1280x720] [--format gray|nv12|bgr]
//                [--pool 6] [--queue 3] [--fast]
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "capture/mock_backend.hpp"
#include "common/block_queue.hpp"
#include "common/frame.hpp"
#include "common/log.hpp"

using namespace std;
using namespace std::chrono;

namespace {

using pdi::BlockQueue;
using pdi::CameraCapability;
using pdi::CameraParams;
using pdi::Frame;
using pdi::MockCameraSource;
using pdi::PixelFormat;

struct Options {
    int frames = 120;
    int pool = 6;
    int queue = 3;
    double fps = 30.0;
    uint32_t width = 1280;
    uint32_t height = 720;
    PixelFormat format = PixelFormat::kGRAY8;
    bool consumer_fast = false;  // 默认让消费者慢一点，制造丢帧，观察 drop-oldest
};

bool parseSize(const string& text, uint32_t* width, uint32_t* height) {
    const auto separator = text.find('x');
    if (separator == string::npos) return false;
    *width = static_cast<uint32_t>(stoul(text.substr(0, separator)));
    *height = static_cast<uint32_t>(stoul(text.substr(separator + 1)));
    return *width > 0 && *height > 0;
}

PixelFormat parseFormat(const string& text) {
    if (text == "gray" || text == "GRAY8") return PixelFormat::kGRAY8;
    if (text == "nv12" || text == "NV12") return PixelFormat::kNV12;
    if (text == "bgr" || text == "BGR888") return PixelFormat::kBGR888;
    return PixelFormat::kUnknown;
}

void usage() {
    printf(
        "用法: pdi_app [--frames N] [--fps F] [--size WxH]\n"
        "              [--format gray|nv12|bgr] [--pool N] [--queue N] [--fast]\n");
}

bool parseArgs(int argc, char** argv, Options* options) {
    for (int index = 1; index < argc; ++index) {
        const string name = argv[index];
        auto takeValue = [&](const char* option) -> string {
            if (index + 1 >= argc) {
                printf("参数 %s 缺少取值\n", option);
                exit(2);
            }
            return argv[++index];
        };
        if (name == "--frames") {
            options->frames = stoi(takeValue("--frames"));
        } else if (name == "--fps") {
            options->fps = stod(takeValue("--fps"));
        } else if (name == "--size") {
            if (!parseSize(takeValue("--size"), &options->width, &options->height)) {
                return false;
            }
        } else if (name == "--format") {
            options->format = parseFormat(takeValue("--format"));
            if (options->format == PixelFormat::kUnknown) return false;
        } else if (name == "--pool") {
            options->pool = stoi(takeValue("--pool"));
        } else if (name == "--queue") {
            options->queue = stoi(takeValue("--queue"));
        } else if (name == "--fast") {
            options->consumer_fast = true;
        } else if (name == "-h" || name == "--help") {
            usage();
            exit(0);
        } else {
            printf("未知参数: %s\n", name.c_str());
            return false;
        }
    }
    return options->frames > 0 && options->pool >= 2 && options->queue >= 1 &&
           options->fps > 0;
}

void dumpCapability(const CameraCapability& caps) {
    printf("\n后端: %s  (%s)\n", caps.backend.c_str(), caps.note.c_str());
    printf("  分辨率:");
    for (const auto& resolution : caps.resolutions) {
        printf(" %ux%u", resolution.width, resolution.height);
    }
    printf("\n  像素格式:");
    for (auto format : caps.formats) printf(" %s", pdi::pixelFormatName(format));
    printf("\n  帧率:     [%.0f, %.0f] step %.1f fps\n", caps.fps.min, caps.fps.max,
           caps.fps.step);
    printf("  曝光:     [%.0f, %.0f] %s\n", caps.exposure.min, caps.exposure.max,
           caps.exposure_unit.c_str());
    printf("  增益:     [%.1f, %.1f] %s\n", caps.gain.min, caps.gain.max,
           caps.gain_unit.c_str());
    printf("  硬触发:   %s   硬件 ROI: %s\n\n",
           caps.supports_hw_trigger ? "支持" : "不支持",
           caps.supports_roi ? "支持" : "不支持");
}

// 用例 1：帧所有权 / 引用计数
int testOwnership(const Options& options) {
    PDI_LOGI("test", "=== 用例 1：帧所有权 ===");

    MockCameraSource camera(options.pool);
    CameraParams params;
    params.width = options.width;
    params.height = options.height;
    params.format = options.format;
    params.fps = options.fps;

    string error_message;
    if (!camera.open(params, &error_message)) {
        PDI_LOGE("test", "open 失败: %s", error_message.c_str());
        return 1;
    }

    int failures = 0;
    {
        Frame original;
        if (!camera.getFrame(original, 200)) {
            PDI_LOGE("test", "取帧失败");
            return 1;
        }
        const uint8_t* address = original.data;
        const uint8_t first_byte = original.data[0];
        PDI_LOGI("test", "取到 frame_id=%llu refCount=%ld",
                 static_cast<unsigned long long>(original.frame_id), original.refCount());

        Frame copy = original;   // 共享同一块缓冲，不拷贝像素
        if (copy.refCount() != 2) {
            PDI_LOGE("test", "复制后引用计数应为 2，实际 %ld", copy.refCount());
            ++failures;
        }
        if (camera.stats().released != 0) {
            PDI_LOGE("test", "还有引用时就归还了缓冲（released=%llu）",
                     static_cast<unsigned long long>(camera.stats().released));
            ++failures;
        }

        original.reset();   // 只少一个引用，缓冲不应归还
        if (!copy.valid() || copy.data != address || copy.data[0] != first_byte) {
            PDI_LOGE("test", "原 Frame 释放后，副本数据被破坏");
            ++failures;
        }
        if (camera.stats().released != 0) {
            PDI_LOGE("test", "副本仍持有却已归还（released=%llu）",
                     static_cast<unsigned long long>(camera.stats().released));
            ++failures;
        }

        copy.reset();   // 最后一个引用释放 → 归还
        if (camera.stats().released != 1) {
            PDI_LOGE("test", "最后一个引用释放后应归还 1 次，实际 %llu",
                     static_cast<unsigned long long>(camera.stats().released));
            ++failures;
        }
    }

    PDI_LOGI("test", "用例 1 %s", failures == 0 ? "通过" : "失败");
    return failures == 0 ? 0 : 1;
}

// 用例 2：生产者 → 有界队列 → 消费者，检查丢弃与归还
int testPipeline(const Options& options) {
    PDI_LOGI("test", "=== 用例 2：流水线 ===");

    MockCameraSource camera(options.pool);
    CameraParams params;
    params.width = options.width;
    params.height = options.height;
    params.format = options.format;
    params.fps = options.fps;

    string error_message;
    if (!camera.open(params, &error_message)) {
        PDI_LOGE("test", "open 失败: %s", error_message.c_str());
        return 1;
    }

    BlockQueue<Frame> frame_queue(static_cast<size_t>(options.queue));
    atomic<bool> still_producing{true};
    atomic<int> produced_count{0};
    atomic<int> consumed_count{0};
    atomic<int> get_failures{0};

    const auto frame_period_us = static_cast<int64_t>(1e6 / options.fps);

    thread producer([&] {
        for (int index = 0; index < options.frames; ++index) {
            Frame frame;
            if (camera.getFrame(frame, 1000)) {
                ++produced_count;
                frame_queue.push(std::move(frame));
            } else {
                ++get_failures;
            }
        }
        still_producing = false;
    });

    const auto start_time = steady_clock::now();
    thread consumer([&] {
        while (still_producing.load() || frame_queue.size() > 0) {
            Frame frame;
            if (!frame_queue.pop(frame, 100)) continue;
            ++consumed_count;
            // 模拟下游分析耗时：默认比采集慢 50%，好让队列溢出
            if (!options.consumer_fast) {
                this_thread::sleep_for(microseconds(frame_period_us * 3 / 2));
            }
        }
    });

    producer.join();
    consumer.join();
    const auto elapsed_ms =
        duration_cast<milliseconds>(steady_clock::now() - start_time).count();

    const auto stats = camera.stats();
    camera.close();

    printf("\n--- 结果 ---\n");
    printf("取帧成功 %d，取帧失败 %d（含无空闲缓冲）\n", produced_count.load(),
           get_failures.load());
    printf("入队后被丢弃(队满) %llu\n",
           static_cast<unsigned long long>(frame_queue.dropped()));
    printf("消费者处理 %d 帧，耗时 %lld ms，平均 %.1f fps\n", consumed_count.load(),
           static_cast<long long>(elapsed_ms),
           elapsed_ms > 0 ? consumed_count.load() * 1000.0 / elapsed_ms : 0.0);
    printf("缓冲池 %zu，峰值借出 %d，归还 %llu，DMA 饥饿 %llu\n", stats.pool_size,
           stats.peak_inflight, static_cast<unsigned long long>(stats.released),
           static_cast<unsigned long long>(stats.starved));

    int failures = 0;
    if (stats.released != stats.produced) {
        PDI_LOGE("test", "帧未全部归还：产出 %llu，归还 %llu（泄漏或重复归还）",
                 static_cast<unsigned long long>(stats.produced),
                 static_cast<unsigned long long>(stats.released));
        ++failures;
    }
    if (stats.peak_inflight > static_cast<int>(stats.pool_size)) {
        PDI_LOGE("test", "峰值借出 %d 超过缓冲池 %zu", stats.peak_inflight,
                 stats.pool_size);
        ++failures;
    }
    const int accounted =
        consumed_count.load() + static_cast<int>(frame_queue.dropped());
    if (accounted != produced_count.load()) {
        PDI_LOGE("test", "账不平：处理 %d + 丢弃 %llu != 取帧 %d", consumed_count.load(),
                 static_cast<unsigned long long>(frame_queue.dropped()),
                 produced_count.load());
        ++failures;
    }

    PDI_LOGI("test", "用例 2 %s", failures == 0 ? "通过" : "失败");
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    // 控制台默认 GBK，而源码与输出都是 UTF-8；切一下代码页，中文才不乱码
    SetConsoleOutputCP(CP_UTF8);
#endif

    Options options;
    if (!parseArgs(argc, argv, &options)) {
        usage();
        return 2;
    }

    MockCameraSource probe(options.pool);
    dumpCapability(probe.capability());

    int result = 0;
    result |= testOwnership(options);
    result |= testPipeline(options);

    printf("\n%s\n", result == 0 ? "全部通过" : "存在失败项");
    return result;
}
