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

namespace {

using pdi::BlockQueue;
using pdi::CameraParams;
using pdi::Frame;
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

bool parseSize(const std::string& s, uint32_t* w, uint32_t* h) {
    const auto pos = s.find('x');
    if (pos == std::string::npos) return false;
    *w = static_cast<uint32_t>(std::stoul(s.substr(0, pos)));
    *h = static_cast<uint32_t>(std::stoul(s.substr(pos + 1)));
    return *w > 0 && *h > 0;
}

PixelFormat parseFormat(const std::string& s) {
    if (s == "gray" || s == "GRAY8") return PixelFormat::kGRAY8;
    if (s == "nv12" || s == "NV12") return PixelFormat::kNV12;
    if (s == "bgr" || s == "BGR888") return PixelFormat::kBGR888;
    return PixelFormat::kUnknown;
}

void usage() {
    std::printf(
        "用法: pdi_app [--frames N] [--fps F] [--size WxH]\n"
        "              [--format gray|nv12|bgr] [--pool N] [--queue N] [--fast]\n");
}

bool parseArgs(int argc, char** argv, Options* o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) {
                std::printf("参数 %s 缺少取值\n", what);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--frames") {
            o->frames = std::stoi(next("--frames"));
        } else if (a == "--fps") {
            o->fps = std::stod(next("--fps"));
        } else if (a == "--size") {
            if (!parseSize(next("--size"), &o->width, &o->height)) return false;
        } else if (a == "--format") {
            o->format = parseFormat(next("--format"));
            if (o->format == PixelFormat::kUnknown) return false;
        } else if (a == "--pool") {
            o->pool = std::stoi(next("--pool"));
        } else if (a == "--queue") {
            o->queue = std::stoi(next("--queue"));
        } else if (a == "--fast") {
            o->consumer_fast = true;
        } else if (a == "-h" || a == "--help") {
            usage();
            std::exit(0);
        } else {
            std::printf("未知参数: %s\n", a.c_str());
            return false;
        }
    }
    return o->frames > 0 && o->pool >= 2 && o->queue >= 1 && o->fps > 0;
}

void dumpCapability(const pdi::CameraCapability& c) {
    std::printf("\n后端: %s  (%s)\n", c.backend.c_str(), c.note.c_str());
    std::printf("  分辨率:");
    for (const auto& r : c.resolutions) std::printf(" %ux%u", r.width, r.height);
    std::printf("\n  像素格式:");
    for (auto f : c.formats) std::printf(" %s", pdi::to_string(f));
    std::printf("\n  帧率:     [%.0f, %.0f] step %.1f fps\n", c.fps.min, c.fps.max,
                c.fps.step);
    std::printf("  曝光:     [%.0f, %.0f] %s\n", c.exposure.min, c.exposure.max,
                c.exposure_unit.c_str());
    std::printf("  增益:     [%.1f, %.1f] %s\n", c.gain.min, c.gain.max,
                c.gain_unit.c_str());
    std::printf("  硬触发:   %s   硬件 ROI: %s\n\n",
                c.supports_hw_trigger ? "支持" : "不支持",
                c.supports_roi ? "支持" : "不支持");
}

// 用例 1：帧所有权 / 引用计数
int testOwnership(const Options& opt) {
    PDI_LOGI("test", "=== 用例 1：帧所有权 ===");

    pdi::MockCameraSource cam(opt.pool);
    CameraParams p;
    p.width = opt.width;
    p.height = opt.height;
    p.format = opt.format;
    p.fps = opt.fps;

    std::string err;
    if (!cam.open(p, &err)) {
        PDI_LOGE("test", "open 失败: %s", err.c_str());
        return 1;
    }

    int failures = 0;
    {
        Frame a;
        if (!cam.getFrame(a, 200)) {
            PDI_LOGE("test", "取帧失败");
            return 1;
        }
        const uint8_t* addr = a.data;
        const uint8_t first_byte = a.data[0];
        PDI_LOGI("test", "取到 frame_id=%llu refCount=%ld",
                 static_cast<unsigned long long>(a.frame_id), a.refCount());

        Frame b = a;  // 共享同一块缓冲
        if (b.refCount() != 2) {
            PDI_LOGE("test", "复制后引用计数应为 2，实际 %ld", b.refCount());
            ++failures;
        }
        if (cam.stats().released != 0) {
            PDI_LOGE("test", "还有引用时就归还了缓冲（released=%llu）",
                     static_cast<unsigned long long>(cam.stats().released));
            ++failures;
        }

        a.reset();  // 只少一个引用，缓冲不应归还
        if (!b.valid() || b.data != addr || b.data[0] != first_byte) {
            PDI_LOGE("test", "原 Frame 释放后，副本数据被破坏");
            ++failures;
        }
        if (cam.stats().released != 0) {
            PDI_LOGE("test", "副本仍持有却已归还（released=%llu）",
                     static_cast<unsigned long long>(cam.stats().released));
            ++failures;
        }

        b.reset();  // 最后一个引用释放 → 归还
        if (cam.stats().released != 1) {
            PDI_LOGE("test", "最后一个引用释放后应归还 1 次，实际 %llu",
                     static_cast<unsigned long long>(cam.stats().released));
            ++failures;
        }
    }

    PDI_LOGI("test", "用例 1 %s", failures == 0 ? "通过" : "失败");
    return failures == 0 ? 0 : 1;
}

// 用例 2：生产者 → 有界队列 → 消费者，检查丢弃与归还
int testPipeline(const Options& opt) {
    PDI_LOGI("test", "=== 用例 2：流水线 ===");

    pdi::MockCameraSource cam(opt.pool);
    CameraParams p;
    p.width = opt.width;
    p.height = opt.height;
    p.format = opt.format;
    p.fps = opt.fps;

    std::string err;
    if (!cam.open(p, &err)) {
        PDI_LOGE("test", "open 失败: %s", err.c_str());
        return 1;
    }

    BlockQueue<Frame> queue(static_cast<std::size_t>(opt.queue));
    std::atomic<bool> producing{true};
    std::atomic<int> produced_counter{0};
    std::atomic<int> consumed_counter{0};
    std::atomic<int> get_fail{0};

    const auto period_us = static_cast<int64_t>(1e6 / opt.fps);

    std::thread producer([&] {
        for (int i = 0; i < opt.frames; ++i) {
            Frame f;
            if (cam.getFrame(f, 1000)) {
                ++produced_counter;
                queue.push(std::move(f));
            } else {
                ++get_fail;
            }
        }
        producing = false;
    });

    const auto t0 = std::chrono::steady_clock::now();
    std::thread consumer([&] {
        while (producing.load() || queue.size() > 0) {
            Frame f;
            if (!queue.pop(f, 100)) continue;
            ++consumed_counter;
            // 模拟下游分析耗时：默认比采集慢 50%，好让队列溢出
            if (!opt.consumer_fast) {
                std::this_thread::sleep_for(std::chrono::microseconds(period_us * 3 / 2));
            }
        }
    });

    producer.join();
    consumer.join();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0)
                                .count();

    const auto st = cam.stats();
    cam.close();

    std::printf("\n--- 结果 ---\n");
    std::printf("取帧成功 %d，取帧失败 %d（含无空闲缓冲）\n", produced_counter.load(),
                get_fail.load());
    std::printf("入队后被丢弃(队满) %llu\n",
                static_cast<unsigned long long>(queue.dropped()));
    std::printf("消费者处理 %d 帧，耗时 %lld ms，平均 %.1f fps\n",
                consumed_counter.load(), static_cast<long long>(elapsed_ms),
                elapsed_ms > 0 ? consumed_counter.load() * 1000.0 / elapsed_ms : 0.0);
    std::printf("缓冲池 %zu，峰值借出 %d，归还 %llu，DMA 饥饿 %llu\n", st.pool_size,
                st.peak_inflight, static_cast<unsigned long long>(st.released),
                static_cast<unsigned long long>(st.starved));

    int failures = 0;
    if (st.released != st.produced) {
        PDI_LOGE("test", "帧未全部归还：产出 %llu，归还 %llu（泄漏或重复归还）",
                 static_cast<unsigned long long>(st.produced),
                 static_cast<unsigned long long>(st.released));
        ++failures;
    }
    if (st.peak_inflight > static_cast<int>(st.pool_size)) {
        PDI_LOGE("test", "峰值借出 %d 超过缓冲池 %zu", st.peak_inflight, st.pool_size);
        ++failures;
    }
    const int accounted = consumed_counter.load() +
                          static_cast<int>(queue.dropped());
    if (accounted != produced_counter.load()) {
        PDI_LOGE("test", "账不平：处理 %d + 丢弃 %llu != 取帧 %d", consumed_counter.load(),
                 static_cast<unsigned long long>(queue.dropped()),
                 produced_counter.load());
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

    Options opt;
    if (!parseArgs(argc, argv, &opt)) {
        usage();
        return 2;
    }

    pdi::MockCameraSource probe(opt.pool);
    dumpCapability(probe.capability());

    int rc = 0;
    rc |= testOwnership(opt);
    rc |= testPipeline(opt);

    std::printf("\n%s\n", rc == 0 ? "全部通过" : "存在失败项");
    return rc;
}
