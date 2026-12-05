#pragma once
// 离线回放后端：把「图片序列」当作相机喂进同一条 HAL 链路。
//
// 为什么需要它（不是可有可无的调试工具）：
//   1. 可复现 —— 真实相机每帧都不同、曝光会漂、零件会动，调 ΔE 阈值和分类阈值时
//      无法判断「这次更好」是改对了还是碰巧。回放输入固定，改一次参数看一次结果。
//   2. 不占硬件 —— 一块板子一个相机，跑一次就独占。回放在 PC 上就能反复跑。
//   3. 做数据集 —— 阶段 1 拍的合格/缺陷样本，拍完直接就是回放素材，不用重复劳动。
//   4. 证据链 —— 论文里「阈值怎么定的」需要同一批图在不同参数下的对比表，来源就是它。
//
// 与在线链路的唯一区别：图片来源。上层代码（队列、算法、判定、日志）一行都不用改。
//
// 支持两种素材：
//   A. PGM 序列（P2/P5，GRAY8）—— 板端 --dump 直接落地，零依赖，最常用
//   B. 裸 YUV 帧文件序列（*.nv12 / *.yuv）—— 由 v4l2-ctl --stream-to 或采集程序产出
// 读不了 MP4：那需要 FFmpeg，与「HAL 不依赖第三方库」的原则冲突。
// 需要 MP4 时先用外部工具转成 PGM 序列（ffmpeg -i in.mp4 frames/%04d.pgm）。
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "capture/icamera_source.hpp"

namespace pdi {

// 一次回放会话的共享状态。令牌持有它，因此「上层还拿着帧」时素材不会被提前释放。
struct PlaybackPool {
    struct Slot {
        std::vector<uint8_t> bytes;   // 这块缓冲的像素数据
        bool in_use = false;          // 借出期间不能被下一帧覆盖
    };
    std::vector<Slot> slots;
    std::mutex pool_mutex;
    std::uint64_t released_count = 0;   // 已归还次数
    std::uint64_t starved_count = 0;    // 无空闲缓冲的次数
    int inflight_count = 0;
    int peak_inflight_count = 0;

    void releaseSlot(int slot_index);
};

struct PlaybackSlotToken {
    std::shared_ptr<PlaybackPool> pool;
    int slot_index = -1;
    ~PlaybackSlotToken();
};

class PlaybackCameraSource : public ICameraSource {
public:
    // source：目录（自动扫描其中的 PGM / NV12 序列）或单个文件
    // pool_size：模拟缓冲池大小，语义与真实后端一致
    explicit PlaybackCameraSource(std::string source, int pool_size = 6);
    ~PlaybackCameraSource() override;

    bool open(const CameraParams& params, std::string* error_message) override;
    bool getFrame(Frame& out, int timeout_ms = 1000) override;
    void close() override;
    const CameraCapability& capability() const override { return caps; }

    CameraStats stats() const override;

    // 已加载的素材帧数（上层可据此决定回放轮次）
    std::size_t frameCount() const { return frames.size(); }
    // 当前播放位置（0 起）
    std::size_t cursor() const { return cursor_position; }
    // 是否循环播放（默认 true：回放通常要反复跑）
    void setLoop(bool enabled) { loop = enabled; }

private:
    struct Clip {
        std::string path;
        uint32_t width = 0;
        uint32_t height = 0;
        PixelFormat format = PixelFormat::kUnknown;
        std::size_t bytes = 0;      // 该帧应有的字节数
    };

    bool scanSource(std::string* error_message);
    bool loadPgmHeader(const std::string& path, Clip* clip, std::string* error_message);
    bool loadYuvClip(const std::string& path, Clip* clip);
    bool loadFrameInto(int slot_index, const Clip& clip, uint64_t frame_id);
    void buildCapability();

    std::string source_path;
    std::vector<Clip> frames;
    std::shared_ptr<PlaybackPool> pool;
    CameraCapability caps;
    CameraParams params;
    bool opened = false;
    bool loop = true;
    std::size_t cursor_position = 0;
    uint32_t stride = 0;
    uint64_t next_frame_id = 0;
    int64_t next_deadline = 0;   // 下一帧应产出的时刻（steady_clock 纳秒）
    // 已产出帧数要单独记：不能靠 released + inflight 反推，
    // 因为上层可能 reset() 提前归还，也可能还拿着帧不释放。
    std::uint64_t produced_count = 0;
};

}  // namespace pdi