#pragma once
// 运行时配置（一份 JSON 文件驱动整个系统）
//
// 为什么按后端分节，而不是把所有字段平铺在一起：
//   同一个「曝光」，V4L2 的单位是「行」（OV13850 范围 4~1660），
//   大恒 Galaxy 的单位是「微秒 / dB」。平铺成 {"exposure": 100} 的话，
//   换相机时 100 行曝光是正常值，100 微秒却几乎全黑——同一个数字
//   在两个后端含义完全不同，必须各占一节，由 camera.type 决定读哪节。
//
// 与命令行参数的关系：
//   配置文件是「底座」，命令行是「临时覆盖」，两者都能改同一字段，
//   命令行优先。调参时用 --size 640x480 比每次改 JSON 快得多，
//   而正式运行时靠配置文件保证可复现。将来 PC 界面下发参数是第三层，
//   优先级最高（板端配置 < 命令行 < 远端下发）。
#include <string>

#include "capture/icamera_source.hpp"

namespace pdi {

// V4L2 分节：单位与 OV13850 这类 sensor 对齐
struct V4l2Config {
    std::string device = "/dev/video0";
    uint32_t width = 1280;
    uint32_t height = 720;
    PixelFormat format = PixelFormat::kNV12;
    double fps = 30.0;
    // 曝光以「行」为单位（sensor 行时间）；0 表示交给自动曝光
    double exposure_lines = 0.0;
    // 增益倍数，0 表示自动
    double gain = 0.0;
    bool hflip = false;
    bool vflip = false;
};

// 大恒分节：单位与 Galaxy SDK 对齐。字段先占好位，等相机到货接后端
struct DahengConfig {
    std::string serial;                  // 空 = 取第一台
    double exposure_us = 8000.0;          // 微秒
    double gain_db = 0.0;                 // dB
    std::string trigger_mode = "off";     // off | software | line0
    std::string pixel_format = "Mono8";
};

// 回放分节
struct PlaybackConfig {
    std::string source = "samples";       // 素材目录或单文件
    double fps = 30.0;
    bool loop = true;
};

struct CameraConfig {
    std::string type = "mock";            // mock | v4l2 | playback | daheng
    int pool_size = 6;                    // 驱动缓冲数（SRS：>= 最慢链路深度 + 2）
    int queue_size = 3;                   // 帧队列深度
    int warmup_frames = 0;                // 打开后丢弃前 N 帧（等 ISP 自动曝光收敛）

    V4l2Config v4l2;
    DahengConfig daheng;
    PlaybackConfig playback;
};

// 检测参数。ΔE 阈值现在是占位值，换相机/光源后必须重标
struct InspectConfig {
    double delta_e_warn = 2.0;
    double delta_e_fail = 4.0;
    int piece_leave_frames = 30;          // 主目标消失多少帧算一件结束
};

struct LogConfig {
    std::string dir = "logs";
    std::string level = "info";           // debug | info | warn | error
};

struct DumpConfig {
    bool enabled = false;
    int count = 0;                        // 存前 N 帧
};

struct Config {
    CameraConfig camera;
    InspectConfig inspect;
    LogConfig log;
    DumpConfig dump;

    // 从 JSON 树填充。缺失的字段保持默认值（配置文件可以只写想改的部分）。
    // 类型写错、取值越界、枚举值不认识时返回 false 并写 error。
    bool fromJson(const class JsonValue& root, std::string* error);

    // 按 camera.type 挑出对应的 CameraParams，供后端 open() 使用。
    // playback 的规格由素材决定，这里只填 source 和 fps。
    CameraParams toCameraParams() const;

    // 把配置转成 "camera.v4l2.exposure_lines" 这类路径可查的形式，
    // 供 PC 界面下发热更新时按路径定位字段。
    bool applyOverride(const std::string& path, const std::string& text_value,
                       std::string* error);
};

// 读取配置文件。文件不存在时返回默认配置（不报错），方便首次运行。
bool loadConfig(const std::string& path, Config* config, std::string* error);

}  // namespace pdi