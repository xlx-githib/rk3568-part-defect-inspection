#include "capture/icamera_source.hpp"

#include <cstdio>

namespace pdi {

bool validateParams(const CameraCapability& cap, const CameraParams& params,
                    std::string* err) {
    auto fail = [err](const std::string& msg) {
        if (err) *err = msg;
        return false;
    };

    if (params.width == 0 || params.height == 0) {
        return fail("分辨率未配置");
    }

    bool res_ok = false;
    for (const auto& r : cap.resolutions) {
        if (r.width == params.width && r.height == params.height) {
            res_ok = true;
            break;
        }
    }
    if (!res_ok) {
        std::string list;
        char buf[64];
        for (const auto& r : cap.resolutions) {
            std::snprintf(buf, sizeof(buf), "%ux%u ", r.width, r.height);
            list += buf;
        }
        return fail("后端 [" + cap.backend + "] 不支持分辨率 " +
                    std::to_string(params.width) + "x" +
                    std::to_string(params.height) + "，可选：" + list);
    }

    bool fmt_ok = false;
    for (auto f : cap.formats) {
        if (f == params.format) {
            fmt_ok = true;
            break;
        }
    }
    if (!fmt_ok) {
        std::string list;
        for (auto f : cap.formats) list += std::string(to_string(f)) + " ";
        return fail("后端 [" + cap.backend + "] 不支持像素格式 " +
                    to_string(params.format) + "，可选：" + list);
    }

    auto in_range = [](const ValueRange& r, double v) {
        if (r.empty()) return true;  // 后端未声明范围时不校验
        return v >= r.min && v <= r.max;
    };

    char buf[160];
    if (!in_range(cap.fps, params.fps)) {
        std::snprintf(buf, sizeof(buf), "帧率 %.1f 超出后端范围 [%.1f, %.1f]",
                      params.fps, cap.fps.min, cap.fps.max);
        return fail(buf);
    }
    if (params.exposure > 0 && !in_range(cap.exposure, params.exposure)) {
        std::snprintf(buf, sizeof(buf), "曝光 %.1f 超出后端范围 [%.1f, %.1f] %s",
                      params.exposure, cap.exposure.min, cap.exposure.max,
                      cap.exposure_unit.c_str());
        return fail(buf);
    }
    if (params.gain > 0 && !in_range(cap.gain, params.gain)) {
        std::snprintf(buf, sizeof(buf), "增益 %.1f 超出后端范围 [%.1f, %.1f] %s",
                      params.gain, cap.gain.min, cap.gain.max,
                      cap.gain_unit.c_str());
        return fail(buf);
    }
    return true;
}

}  // namespace pdi
