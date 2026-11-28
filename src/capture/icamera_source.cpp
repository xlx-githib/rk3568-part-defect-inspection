#include "capture/icamera_source.hpp"

#include <cstdio>

using namespace std;

namespace pdi {

bool validateParams(const CameraCapability& caps, const CameraParams& params,
                    string* error_message) {
    auto reject = [error_message](const string& reason) {
        if (error_message) *error_message = reason;
        return false;
    };

    if (params.width == 0 || params.height == 0) {
        return reject("分辨率未配置");
    }

    // 分辨率必须在后端枚举出的列表里
    bool resolution_supported = false;
    for (const auto& resolution : caps.resolutions) {
        if (resolution.width == params.width && resolution.height == params.height) {
            resolution_supported = true;
            break;
        }
    }
    if (!resolution_supported) {
        string candidates;
        char text[64];
        for (const auto& resolution : caps.resolutions) {
            snprintf(text, sizeof(text), "%ux%u ", resolution.width, resolution.height);
            candidates += text;
        }
        return reject("后端 [" + caps.backend + "] 不支持分辨率 " +
                      to_string(params.width) + "x" + to_string(params.height) +
                      "，可选：" + candidates);
    }

    // 像素格式同理
    bool format_supported = false;
    for (auto supported_format : caps.formats) {
        if (supported_format == params.format) {
            format_supported = true;
            break;
        }
    }
    if (!format_supported) {
        string candidates;
        for (auto supported_format : caps.formats) {
            candidates += string(pixelFormatName(supported_format)) + " ";
        }
        return reject("后端 [" + caps.backend + "] 不支持像素格式 " +
                      pixelFormatName(params.format) + "，可选：" + candidates);
    }

    // 后端没声明范围（min==max）时跳过该项校验
    auto within = [](const ValueRange& range, double value) {
        if (range.empty()) return true;
        return value >= range.min && value <= range.max;
    };

    char text[160];
    if (!within(caps.fps, params.fps)) {
        snprintf(text, sizeof(text), "帧率 %.1f 超出后端范围 [%.1f, %.1f]", params.fps,
                 caps.fps.min, caps.fps.max);
        return reject(text);
    }
    if (params.exposure > 0 && !within(caps.exposure, params.exposure)) {
        snprintf(text, sizeof(text), "曝光 %.1f 超出后端范围 [%.1f, %.1f] %s",
                 params.exposure, caps.exposure.min, caps.exposure.max,
                 caps.exposure_unit.c_str());
        return reject(text);
    }
    if (params.gain > 0 && !within(caps.gain, params.gain)) {
        snprintf(text, sizeof(text), "增益 %.1f 超出后端范围 [%.1f, %.1f] %s",
                 params.gain, caps.gain.min, caps.gain.max, caps.gain_unit.c_str());
        return reject(text);
    }
    return true;
}

}  // namespace pdi
