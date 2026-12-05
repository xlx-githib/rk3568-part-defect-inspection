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
#include <memory>
#include <optional>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#include "capture/icamera_source.hpp"
#include "capture/mock_backend.hpp"
#include "capture/playback_backend.hpp"
#include "common/block_queue.hpp"
#include "common/config.hpp"
#include "common/frame.hpp"
#include "common/log.hpp"

#if defined(PDI_HAS_V4L2)
#include "capture/v4l2_backend.hpp"
#endif

using namespace std;
using namespace std::chrono;

namespace {

using pdi::BlockQueue;
using pdi::CameraCapability;
using pdi::CameraConfig;
using pdi::CameraParams;
using pdi::Frame;
using pdi::ICameraSource;
using pdi::MockCameraSource;
using pdi::PixelFormat;
using pdi::PlaybackCameraSource;
// 不能直接 using pdi::Config：Windows SDK 头里有个全局 Config，
// 同名的局部声明会触发 C4459「隐藏了全局声明」，用别名彻底避开。
using AppConfig = pdi::Config;

struct Options {
    string config_path = "config/pdi.json";

    // 下面这些都是「命令行覆盖项」：有值才覆盖配置文件。
    // 用 optional 而不是哨兵值（比如 fps=-1），是为了让「用户没写」和
    // 「用户写了 0」能区分开——config 里 exposure_lines=0 表示自动曝光，
    // 是个合法值，不能用 0 当「未指定」。
    std::optional<string> backend;        // mock | v4l2 | playback
    std::optional<string> device;         // 仅 v4l2 使用
    std::optional<string> source;         // 仅 playback 使用：素材目录或单文件
    std::optional<int> frames;
    std::optional<int> pool;
    std::optional<int> queue;
    std::optional<double> fps;
    std::optional<double> exposure;       // 仅 v4l2 使用，单位是「行」；0 = 自动曝光
    std::optional<uint32_t> width;
    std::optional<uint32_t> height;
    std::optional<PixelFormat> format;
    std::optional<int> dump_frames;       // >0 时把前 N 帧的灰度图存成 PGM
    std::optional<int> warmup;            // 丢弃前 N 帧（ISP 自动曝光/白平衡收敛用）
    std::optional<bool> flip_horizontal;  // 模组倒装时开
    std::optional<bool> flip_vertical;
    bool consumer_fast = false;           // 默认让消费者慢一点，制造丢帧，观察 drop-oldest
};

// 把「配置文件」和「命令行覆盖项」合成为最终运行参数。
// 优先级：命令行 > 配置文件 > 内置默认值
AppConfig mergeOptions(const Options& options) {
    AppConfig config;
    string error;
    if (!loadConfig(options.config_path, &config, &error)) {
        // 配置文件存在但写错了：必须报错退出，不能悄悄用默认值，
        // 否则用户以为参数生效了，实际在用默认值跑实验。
        PDI_LOGE("main", "配置加载失败: %s", error.c_str());
        exit(1);
    }

    if (options.backend) config.camera.type = *options.backend;
    if (options.pool) config.camera.pool_size = *options.pool;
    if (options.queue) config.camera.queue_size = *options.queue;
    if (options.warmup) config.camera.warmup_frames = *options.warmup;
    if (options.device) config.camera.v4l2.device = *options.device;
    if (options.source) config.camera.playback.source = *options.source;
    if (options.width) config.camera.v4l2.width = *options.width;
    if (options.height) config.camera.v4l2.height = *options.height;
    if (options.format) config.camera.v4l2.format = *options.format;
    // 曝光只写 v4l2 分节：它的单位是「行」，而 Galaxy 是微秒，同一个数字两边含义完全不同
    if (options.exposure) config.camera.v4l2.exposure_lines = *options.exposure;
    if (options.fps) {
        // 帧率两个分节各有一份，按当前后端写到对应地方
        config.camera.v4l2.fps = *options.fps;
        config.camera.playback.fps = *options.fps;
    }
    if (options.flip_horizontal) {
        config.camera.v4l2.hflip = *options.flip_horizontal;
    }
    if (options.flip_vertical) config.camera.v4l2.vflip = *options.flip_vertical;
    if (options.dump_frames) {
        config.dump.count = *options.dump_frames;
        config.dump.enabled = *options.dump_frames > 0;
    }

    // 合并完把「真正生效的值」打一遍。
    // 配置文件加载时已经打过一次，但那只是文件里的值；命令行覆盖之后
    // 到底是多少，只有这里打了才说得清楚。调参时看这一行就够了。
    PDI_LOGI("main", "生效配置: backend=%s pool=%d queue=%d warmup=%d fps=%.1f",
             config.camera.type.c_str(), config.camera.pool_size,
             config.camera.queue_size, config.camera.warmup_frames,
             config.camera.v4l2.fps);
    return config;
}

// 按名字创建后端。换相机只在这里加一个分支
unique_ptr<ICameraSource> createCamera(const AppConfig& config) {
    const string& backend = config.camera.type;
    if (backend == "mock") {
        return make_unique<MockCameraSource>(config.camera.pool_size);
    }
    if (backend == "v4l2") {
#if defined(PDI_HAS_V4L2)
        return make_unique<pdi::V4l2Backend>(config.camera.pool_size);
#else
        PDI_LOGE("main", "当前平台未编译 V4L2 后端（V4L2 只在 Linux 上可用）");
        return nullptr;
#endif
    }
    if (backend == "playback") {
        if (config.camera.playback.source.empty()) {
            PDI_LOGE("main",
                     "playback 后端需要素材目录（配置 camera.playback.source "
                     "或命令行 --source，如 --source shots）");
            return nullptr;
        }
        return make_unique<PlaybackCameraSource>(config.camera.playback.source,
                                                 config.camera.pool_size);
    }
    if (backend == "daheng") {
        PDI_LOGE("main", "大恒后端尚未适配（等待 Galaxy SDK 与相机到货）");
        return nullptr;
    }
    PDI_LOGE("main", "未知后端: %s（可选 mock / v4l2 / playback / daheng）",
             backend.c_str());
    return nullptr;
}

CameraParams makeParams(const CameraConfig& camera) {
    // 直接复用 Config 的映射逻辑，避免两套参数拼装代码各写一遍而漂移
    AppConfig config;
    config.camera = camera;
    return config.toCameraParams();
}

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
        "用法: pdi_app [--config FILE] [--backend mock|v4l2|playback|daheng] [--device /dev/videoX]\n"
        "              [--source DIR] [--frames N] [--fps F] [--size WxH]\n"
        "              [--format gray|nv12|bgr] [--exposure LINES] [--pool N] [--queue N]\n"
        "              [--dump N] [--warmup N] [--flip none|h|v|both] [--fast]\n"
        "\n"
        "  --config   配置文件路径（默认 config/pdi.json；文件不存在则用内置默认值）\n"
        "             命令行参数优先于配置文件，用于临时调参\n"
        "  --backend  mock=合成帧（无需相机） v4l2=真实摄像头（仅 Linux）\n"
        "             playback=离线回放（把图片序列当真相机，链路与在线完全一致）\n"
        "             daheng=大恒工业相机（尚未适配）\n"
        "  --source   回放素材目录或单文件，支持 .pgm（P5 二进制）与 .nv12/.yuv\n"
        "  --exposure V4L2 曝光值，单位是「行」，0 = 自动曝光（OV13850 约 4~1660）\n"
        "  --pool     驱动缓冲个数（v4l2）/ 模拟缓冲池大小（mock、playback）\n"
        "  --dump     把前 N 帧的亮度图写成 PGM，用于确认画面是否正常\n"
        "  --warmup   打开后先丢弃 N 帧再开始处理（ISP 自动曝光/白平衡需要几帧收敛）\n"
        "  --flip     图像翻转：模组倒装时用（h=左右 v=上下 both=180°）\n");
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
        if (name == "--config") {
            options->config_path = takeValue("--config");
        } else if (name == "--backend") {
            options->backend = takeValue("--backend");
        } else if (name == "--device") {
            options->device = takeValue("--device");
        } else if (name == "--source") {
            options->source = takeValue("--source");
        } else if (name == "--frames") {
            options->frames = stoi(takeValue("--frames"));
        } else if (name == "--fps") {
            options->fps = stod(takeValue("--fps"));
        } else if (name == "--size") {
            uint32_t width = 0;
            uint32_t height = 0;
            if (!parseSize(takeValue("--size"), &width, &height)) return false;
            options->width = width;
            options->height = height;
        } else if (name == "--format") {
            const PixelFormat format = parseFormat(takeValue("--format"));
            if (format == PixelFormat::kUnknown) return false;
            options->format = format;
        } else if (name == "--exposure") {
            options->exposure = stod(takeValue("--exposure"));
        } else if (name == "--pool") {
            options->pool = stoi(takeValue("--pool"));
        } else if (name == "--queue") {
            options->queue = stoi(takeValue("--queue"));
        } else if (name == "--dump") {
            options->dump_frames = stoi(takeValue("--dump"));
        } else if (name == "--warmup") {
            options->warmup = stoi(takeValue("--warmup"));
        } else if (name == "--flip") {
            const string value = takeValue("--flip");
            if (value == "none") {
                options->flip_horizontal = false;
                options->flip_vertical = false;
            } else if (value == "h") {
                options->flip_horizontal = true;
                options->flip_vertical = false;
            } else if (value == "v") {
                options->flip_horizontal = false;
                options->flip_vertical = true;
            } else if (value == "both") {
                options->flip_horizontal = true;
                options->flip_vertical = true;
            } else {
                printf("--flip 只接受 none|h|v|both\n");
                return false;
            }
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
    // 注意：不能在这里校验 frames/pool/fps 的取值了——它们可能是「未指定」，
    // 真实生效值要等配置合并完才知道。校验挪到 main 里合并之后做。
    return true;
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

// 把帧的亮度平面写成 PGM（P5 二进制灰度），不依赖任何图像库
bool dumpGrayPgm(const Frame& frame, int index) {
    if (!frame.valid()) return false;
    if (frame.format != PixelFormat::kGRAY8 && frame.format != PixelFormat::kNV12) {
        PDI_LOGW("dump", "只支持 GRAY8/NV12 存 PGM，当前是 %s",
                 pdi::pixelFormatName(frame.format));
        return false;
    }
    char path[128];
    snprintf(path, sizeof(path), "shots/frame_%04d.pgm", index);
    FILE* file = fopen(path, "wb");
    if (!file) {
        PDI_LOGW("dump", "无法写入 %s", path);
        return false;
    }
    fprintf(file, "P5\n%u %u\n255\n", frame.width, frame.height);
    for (uint32_t row = 0; row < frame.height; ++row) {
        fwrite(frame.data + static_cast<size_t>(row) * frame.stride, 1, frame.width, file);
    }
    fclose(file);
    return true;
}

void ensureDumpDirectory() {
#if defined(_WIN32)
    _mkdir("shots");
#else
    mkdir("shots", 0755);
#endif
}

// 用例 1：帧所有权 / 引用计数
int testOwnership(ICameraSource& camera, const CameraConfig& camera_config) {
    PDI_LOGI("test", "=== 用例 1：帧所有权 ===");

    string error_message;
    if (!camera.open(makeParams(camera_config), &error_message)) {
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

    camera.close();
    PDI_LOGI("test", "用例 1 %s", failures == 0 ? "通过" : "失败");
    return failures == 0 ? 0 : 1;
}

// 用例 2：生产者 → 有界队列 → 消费者，检查丢弃与归还
int testPipeline(ICameraSource& camera, const AppConfig& config, int frames,
                 bool consumer_fast) {
    PDI_LOGI("test", "=== 用例 2：流水线 ===");

    string error_message;
    if (!camera.open(makeParams(config.camera), &error_message)) {
        PDI_LOGE("test", "open 失败: %s", error_message.c_str());
        return 1;
    }

    if (config.dump.enabled && config.dump.count > 0) ensureDumpDirectory();

    // 预热：丢掉前 N 帧，等 ISP 自动曝光/白平衡收敛。
    // 板端实测：STREAMON 后第 1 帧的 Y 上限只有 127（一半量程），
    // 说明 AE 尚未收敛；跳过几帧后画面才正常。
    if (config.camera.warmup_frames > 0) {
        PDI_LOGI("test", "预热：丢弃前 %d 帧", config.camera.warmup_frames);
        for (int index = 0; index < config.camera.warmup_frames; ++index) {
            Frame discard;
            if (!camera.getFrame(discard, 1000)) break;
        }
    }

    BlockQueue<Frame> frame_queue(static_cast<size_t>(config.camera.queue_size));
    atomic<bool> still_producing{true};
    atomic<int> produced_count{0};
    atomic<int> consumed_count{0};
    atomic<int> get_failures{0};

    const double effective_fps = config.camera.type == "playback"
                                     ? config.camera.playback.fps
                                     : config.camera.v4l2.fps;
    const auto frame_period_us =
        static_cast<int64_t>(1e6 / (effective_fps > 0.0 ? effective_fps : 30.0));

    thread producer([&] {
        for (int index = 0; index < frames; ++index) {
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
    int dumped = 0;
    thread consumer([&] {
        while (still_producing.load() || frame_queue.size() > 0) {
            Frame frame;
            if (!frame_queue.pop(frame, 100)) continue;
            ++consumed_count;
            // 存几张图，用来肉眼确认画面不是全黑/花屏
            if (config.dump.enabled && dumped < config.dump.count) {
                if (dumpGrayPgm(frame, dumped)) ++dumped;
            }
            // 模拟下游分析耗时：默认比采集慢 50%，好让队列溢出
            if (!consumer_fast) {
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
    printf("缓冲池 %zu，峰值借出 %d，归还 %llu，异常 %llu，超时 %llu\n",
           stats.pool_size, stats.peak_inflight,
           static_cast<unsigned long long>(stats.released),
           static_cast<unsigned long long>(stats.starved),
           static_cast<unsigned long long>(stats.timeouts));
    if (dumped > 0) printf("已存图 %d 张到 shots/（PGM，可用 GIMP/IrfanView 打开）\n", dumped);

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

// 用例 3：配置覆盖（PC 界面下发的唯一入口）
//
// 为什么值得单独测：Config::applyOverride 是将来「PC 远程改参数」走的路径，
// 而它和「读 JSON 文件」是两套完全独立的代码。JSON 那边有 readInt/readDouble
// 统一把关，applyOverride 这边是手写 if 链，很容易漏掉某个字段的范围检查。
// 一旦漏了，PC 界面就能把板子改成 pool_size=0 这种必崩的状态。
int testConfigOverride() {
    PDI_LOGI("test", "=== 用例 3：配置路径覆盖 ===");
    int failures = 0;

    struct Case {
        const char* path;
        const char* value;
        bool expect_ok;
    };
    // 合法值应当被接受；非法值（越界、类型错、未知路径）必须被拒绝
    const Case cases[] = {
        {"camera.pool_size", "8", true},
        {"camera.queue_size", "4", true},
        {"camera.warmup_frames", "20", true},
        {"camera.v4l2.exposure_lines", "800", true},
        {"camera.v4l2.exposure_lines", "0", true},        // 0 = 自动曝光，合法
        {"camera.v4l2.gain", "3.5", true},
        {"camera.v4l2.fps", "60", true},
        {"camera.v4l2.format", "gray8", true},
        {"camera.v4l2.hflip", "true", true},
        {"camera.daheng.exposure_us", "8000", true},
        {"camera.daheng.gain_db", "6", true},
        {"camera.playback.source", "shots", true},
        {"camera.playback.loop", "false", true},
        {"inspect.delta_e_warn", "1.5", true},
        {"inspect.delta_e_fail", "6", true},
        {"inspect.delta_e_fail", "1", false},             // 比 warn 还小
        {"inspect.piece_leave_frames", "45", true},
        {"log.dir", "/userdata/logs", true},
        {"log.level", "debug", true},
        {"log.level", "verbose", false},                  // 枚举外
        {"dump.enabled", "true", true},
        {"dump.count", "100", true},
        // ---- 以下必须被拒绝 ----
        {"camera.pool_size", "0", false},                 // 太小会让链路饿死
        {"camera.pool_size", "100", false},
        {"camera.pool_size", "6.5", false},               // 整数位不接受小数
        {"camera.queue_size", "0", false},
        {"camera.v4l2.exposure_lines", "-1", false},
        {"camera.daheng.trigger_mode", "hardware", false},  // 枚举外
        {"camera.v4l2.exposure_lines", "abc", false},
        {"camera.no_such_field", "1", false},
    };

    AppConfig config;
    for (const Case& item : cases) {
        string error;
        const bool ok = config.applyOverride(item.path, item.value, &error);
        if (ok != item.expect_ok) {
            PDI_LOGE("test", "%s = \"%s\" 期望 %s，实际 %s（%s）", item.path, item.value,
                     item.expect_ok ? "接受" : "拒绝", ok ? "接受" : "拒绝", error.c_str());
            ++failures;
        } else if (!ok && error.empty()) {
            // 拒绝时必须给出原因，否则 PC 界面只能弹一个空对话框
            PDI_LOGE("test", "%s = \"%s\" 被拒绝但没给错误信息", item.path, item.value);
            ++failures;
        }
    }

    // 覆盖后值要真的写进去了
    if (config.camera.v4l2.exposure_lines != 0.0) {
        PDI_LOGE("test", "exposure_lines 覆盖后应为 0，实际 %g",
                 config.camera.v4l2.exposure_lines);
        ++failures;
    }
    if (config.inspect.delta_e_fail != 6.0) {
        PDI_LOGE("test", "delta_e_fail 覆盖后应为 6，实际 %g", config.inspect.delta_e_fail);
        ++failures;
    }
    // 被拒绝的赋值不能留下痕迹。若 applyOverride 先把值写进成员再校验，
    // 就会出现「PC 界面收到失败，但板子实际已经用上了非法值」这种欺骗性状态。
    if (config.log.level != "debug") {
        PDI_LOGE("test", "log.level 被拒绝的覆盖污染了配置，实际 %s",
                 config.log.level.c_str());
        ++failures;
    }

    PDI_LOGI("test", "用例 3 %s（%zu 个用例）",
             failures == 0 ? "通过" : "失败", sizeof(cases) / sizeof(cases[0]));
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

    // 配置文件为底，命令行覆盖
    AppConfig config = mergeOptions(options);

    // 合并完才有确定值，此时校验才准确
    if (config.camera.pool_size < 2) {
        PDI_LOGE("main", "缓冲区数 %d 太小（至少 2，建议 >= 最慢链路深度 + 2）",
                 config.camera.pool_size);
        return 2;
    }
    if (config.camera.queue_size < 1) {
        PDI_LOGE("main", "队列深度 %d 至少要 1", config.camera.queue_size);
        return 2;
    }
    const int frames = options.frames.value_or(120);
    if (frames <= 0) {
        PDI_LOGE("main", "帧数 %d 必须为正", frames);
        return 2;
    }

    auto camera = createCamera(config);
    if (!camera) return 2;

    // 先打开一次，把真实能力查出来（v4l2 的能力只有打开设备后才知道）
    string error_message;
    if (!camera->open(makeParams(config.camera), &error_message)) {
        PDI_LOGE("main", "打开后端失败: %s", error_message.c_str());
        return 1;
    }
    dumpCapability(camera->capability());
    camera->close();

    int result = 0;
    result |= testOwnership(*camera, config.camera);
    result |= testPipeline(*camera, config, frames, options.consumer_fast);
    result |= testConfigOverride();

    printf("\n%s\n", result == 0 ? "全部通过" : "存在失败项");
    return result;
}
