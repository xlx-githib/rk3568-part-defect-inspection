#include "common/config.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common/json.hpp"
#include "common/log.hpp"

using namespace std;

namespace pdi {
namespace {

// ---------- 取值helper：都在「缺字段」时静默放过，只在「写错了」时报错 ----------
//
// 这是配置读取的关键设计：配置文件允许只写想改的部分（增量配置），
// 所以字段不存在不算错误；但字段存在而类型/取值不对必须立刻报错，
// 否则用户会以为改生效了，实际被默认值掩盖。

bool readBool(const JsonValue& parent, const char* key, bool* out, string* error) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isBool()) {
        *error = string("字段 ") + key + " 需要布尔值 true/false";
        return false;
    }
    *out = node->asBool();
    return true;
}

bool readInt(const JsonValue& parent, const char* key, int* out, string* error,
             int minimum, int maximum) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isNumber()) {
        *error = string("字段 ") + key + " 需要数字";
        return false;
    }
    const int value = node->asInt();
    if (value < minimum || value > maximum) {
        char text[160];
        snprintf(text, sizeof(text), "字段 %s = %d 超出允许范围 [%d, %d]", key, value,
                 minimum, maximum);
        *error = text;
        return false;
    }
    *out = value;
    return true;
}

// uint32_t 单独一个函数：不能拿 int* 去 reinterpret_cast 一个 uint32_t*，
// 那是严格别名违规（UB），在 -O2 下可能被优化出诡异行为。
bool readU32(const JsonValue& parent, const char* key, uint32_t* out, string* error,
             int minimum, int maximum) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isNumber()) {
        *error = string("字段 ") + key + " 需要数字";
        return false;
    }
    const int value = node->asInt();
    if (value < minimum || value > maximum) {
        char text[160];
        snprintf(text, sizeof(text), "字段 %s = %d 超出允许范围 [%d, %d]", key, value,
                 minimum, maximum);
        *error = text;
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool readDouble(const JsonValue& parent, const char* key, double* out, string* error,
                double minimum, double maximum) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isNumber()) {
        *error = string("字段 ") + key + " 需要数字";
        return false;
    }
    const double value = node->asNumber();
    if (value < minimum || value > maximum) {
        char text[160];
        snprintf(text, sizeof(text), "字段 %s = %g 超出允许范围 [%g, %g]", key, value,
                 minimum, maximum);
        *error = text;
        return false;
    }
    *out = value;
    return true;
}

bool readString(const JsonValue& parent, const char* key, string* out, string* error) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isString()) {
        *error = string("字段 ") + key + " 需要字符串（记得加双引号）";
        return false;
    }
    *out = node->asString();
    return true;
}

// 像素格式字符串 ↔ 枚举。配置里写 "nv12" 比写数字可读。
bool parseFormatName(const string& name, PixelFormat* out) {
    string lower;
    for (char c : name) lower.push_back(static_cast<char>(tolower(c)));
    if (lower == "gray" || lower == "gray8") *out = PixelFormat::kGRAY8;
    else if (lower == "nv12") *out = PixelFormat::kNV12;
    else if (lower == "bgr" || lower == "bgr888") *out = PixelFormat::kBGR888;
    else if (lower == "rgb" || lower == "rgb888") *out = PixelFormat::kRGB888;
    else if (lower == "bayer" || lower == "bayerrg8") *out = PixelFormat::kBAYERRG8;
    else return false;
    return true;
}

bool readFormat(const JsonValue& parent, const char* key, PixelFormat* out,
                string* error) {
    const JsonValue* node = parent.find(key);
    if (node == nullptr || node->isNull()) return true;
    if (!node->isString()) {
        *error = string("字段 ") + key + " 需要字符串，例如 \"nv12\"";
        return false;
    }
    const string name = node->asString();
    if (!parseFormatName(name, out)) {
        *error = string("字段 ") + key + " 的像素格式 \"" + name +
                 "\" 无法识别，可选 gray / nv12 / bgr / rgb / bayer";
        return false;
    }
    return true;
}

// 取子对象，缺失时返回 nullptr（不是错误）
const JsonValue* child(const JsonValue& parent, const char* key) {
    const JsonValue* node = parent.find(key);
    return (node != nullptr && node->isObject()) ? node : nullptr;
}

}  // namespace

// ============================ 从 JSON 填充 ============================

bool Config::fromJson(const JsonValue& root, string* error) {
    string local_error;
    if (error == nullptr) error = &local_error;

    if (!root.isObject()) {
        *error = "配置文件的根节点必须是对象 { ... }";
        return false;
    }

    // ---- camera ----
    // 局部变量名加 node_ 前缀：直接叫 camera / inspect 会遮蔽同名成员，
    // MSVC 的 C4458 会警告，读代码时也容易误以为在改成员。
    if (const JsonValue* node_camera = child(root, "camera")) {
        if (!readString(*node_camera, "type", &this->camera.type, error)) return false;
        if (this->camera.type != "mock" && this->camera.type != "v4l2" &&
            this->camera.type != "playback" && this->camera.type != "daheng") {
            *error = "camera.type 只能是 mock / v4l2 / playback / daheng，实际写了 \"" +
                     this->camera.type + "\"";
            return false;
        }
        if (!readInt(*node_camera, "pool_size", &this->camera.pool_size, error, 2, 32)) {
            return false;
        }
        if (!readInt(*node_camera, "queue_size", &this->camera.queue_size, error, 1,
                     64)) {
            return false;
        }
        if (!readInt(*node_camera, "warmup_frames", &this->camera.warmup_frames, error, 0,
                     1000)) {
            return false;
        }

        if (const JsonValue* v4l2 = child(*node_camera, "v4l2")) {
            V4l2Config& target = this->camera.v4l2;
            if (!readString(*v4l2, "device", &target.device, error)) return false;
            if (!readU32(*v4l2, "width", &target.width, error, 1, 8192)) return false;
            if (!readU32(*v4l2, "height", &target.height, error, 1, 8192)) return false;
            if (!readFormat(*v4l2, "format", &target.format, error)) return false;
            if (!readDouble(*v4l2, "fps", &target.fps, error, 0.0, 240.0)) return false;
            if (!readDouble(*v4l2, "exposure_lines", &target.exposure_lines, error, 0.0,
                            100000.0)) {
                return false;
            }
            if (!readDouble(*v4l2, "gain", &target.gain, error, 0.0, 100.0)) return false;
            if (!readBool(*v4l2, "hflip", &target.hflip, error)) return false;
            if (!readBool(*v4l2, "vflip", &target.vflip, error)) return false;
        }

        if (const JsonValue* daheng = child(*node_camera, "daheng")) {
            DahengConfig& target = this->camera.daheng;
            if (!readString(*daheng, "serial", &target.serial, error)) return false;
            if (!readDouble(*daheng, "exposure_us", &target.exposure_us, error, 0.0,
                            1000000.0)) {
                return false;
            }
            if (!readDouble(*daheng, "gain_db", &target.gain_db, error, 0.0, 48.0)) {
                return false;
            }
            if (!readString(*daheng, "trigger_mode", &target.trigger_mode, error)) {
                return false;
            }
            if (!readString(*daheng, "pixel_format", &target.pixel_format, error)) {
                return false;
            }
        }

        if (const JsonValue* playback = child(*node_camera, "playback")) {
            PlaybackConfig& target = this->camera.playback;
            if (!readString(*playback, "source", &target.source, error)) return false;
            if (!readDouble(*playback, "fps", &target.fps, error, 0.0, 240.0)) {
                return false;
            }
            if (!readBool(*playback, "loop", &target.loop, error)) return false;
        }
    }

    // ---- inspect ----
    if (const JsonValue* node_inspect = child(root, "inspect")) {
        if (!readDouble(*node_inspect, "delta_e_warn", &this->inspect.delta_e_warn,
                        error, 0.0, 100.0)) {
            return false;
        }
        if (!readDouble(*node_inspect, "delta_e_fail", &this->inspect.delta_e_fail,
                        error, 0.0, 100.0)) {
            return false;
        }
        if (!readInt(*node_inspect, "piece_leave_frames",
                     &this->inspect.piece_leave_frames, error, 1, 10000)) {
            return false;
        }
        if (this->inspect.delta_e_fail < this->inspect.delta_e_warn) {
            // 不用 to_string：它会把 2.0 印成 "2.000000"，%g 才给出 2 和 4.5 这种人读的形式
            char text[256];
            snprintf(text, sizeof(text),
                     "inspect.delta_e_fail (%g) 不能小于 delta_e_warn (%g)："
                     "失败阈值必须比警告阈值更宽松，才可能先警告后判废",
                     this->inspect.delta_e_fail, this->inspect.delta_e_warn);
            *error = text;
            return false;
        }
    }

    // ---- log ----
    if (const JsonValue* node_log = child(root, "log")) {
        if (!readString(*node_log, "dir", &this->log.dir, error)) return false;
        if (!readString(*node_log, "level", &this->log.level, error)) return false;
        if (this->log.level != "debug" && this->log.level != "info" &&
            this->log.level != "warn" && this->log.level != "error") {
            *error = "log.level 只能是 debug / info / warn / error，实际写了 \"" +
                     this->log.level + "\"";
            return false;
        }
    }

    // ---- dump ----
    if (const JsonValue* node_dump = child(root, "dump")) {
        if (!readBool(*node_dump, "enabled", &this->dump.enabled, error)) return false;
        if (!readInt(*node_dump, "count", &this->dump.count, error, 0, 100000)) {
            return false;
        }
    }

    // ---- 跨字段一致性：这里能查的比 validateParams 更早 ----
    if (this->camera.warmup_frames < 0) {
        *error = "camera.warmup_frames 不能为负";
        return false;
    }
    if (this->camera.type == "playback" && this->camera.playback.source.empty()) {
        *error = "camera.type = playback 时 camera.playback.source 不能为空";
        return false;
    }

    return true;
}

// ============================ 转成后端参数 ============================

CameraParams Config::toCameraParams() const {
    CameraParams params;
    params.buffer_count = camera.pool_size;

    if (camera.type == "v4l2") {
        params.device = camera.v4l2.device;
        params.width = camera.v4l2.width;
        params.height = camera.v4l2.height;
        params.format = camera.v4l2.format;
        params.fps = camera.v4l2.fps;
        params.exposure = camera.v4l2.exposure_lines;
        params.gain = camera.v4l2.gain;
        params.flip_horizontal = camera.v4l2.hflip;
        params.flip_vertical = camera.v4l2.vflip;
    } else if (camera.type == "daheng") {
        params.device = camera.daheng.serial;
        // 大恒的曝光单位是微秒，直接透传；分辨率由相机型号决定，
        // 这里先置 0，真正接后端时从 capability() 里挑一个
        params.exposure = camera.daheng.exposure_us;
        params.gain = camera.daheng.gain_db;
    } else if (camera.type == "playback") {
        params.device = camera.playback.source.empty() ? "samples"
                                                       : camera.playback.source;
        params.fps = camera.playback.fps;
        // 宽高/格式由素材决定，PlaybackCameraSource::open() 会补全
    } else {
        // mock：什么都不用设置，用默认值即可
        params.fps = 30.0;
        params.width = 1280;
        params.height = 720;
        params.format = PixelFormat::kGRAY8;
    }
    return params;
}

// ============================ 路径覆盖（PC 界面下发用） ============================

bool Config::applyOverride(const string& path, const string& text_value, string* error) {
    string local_error;
    if (error == nullptr) error = &local_error;

    // 按路径逐个字段改。路径就来自配置文件里的键名，PC 界面用同一份 schema
    // 生成控件，所以两边不会漂移。将来协议里一条 set 命令就是这个函数。
    auto toNumber = [&](double* out) {
        char* end = nullptr;
        const double value = strtod(text_value.c_str(), &end);
        if (end == nullptr || *end != '\0') {
            *error = "字段 " + path + " 需要数字，收到 \"" + text_value + "\"";
            return false;
        }
        *out = value;
        return true;
    };
    auto toDoubleAsU32 = [&](uint32_t* out) {
        double value = 0.0;
        if (!toNumber(&value)) return false;
        if (value <= 0.0 || value > 8192.0) {
            *error = "字段 " + path + " 取值 " + text_value + " 不合理（1~8192）";
            return false;
        }
        *out = static_cast<uint32_t>(value);
        return true;
    };
    // 带范围的数值校验。远程下发和读配置文件必须用同一套边界值，
    // 否则 PC 界面能把板子改成 pool_size=0 这种必崩的状态。
    auto toDoubleInRange = [&](double* out, double minimum, double maximum) {
        double value = 0.0;
        if (!toNumber(&value)) return false;
        if (value < minimum || value > maximum) {
            char text[192];
            snprintf(text, sizeof(text), "字段 %s = %g 超出允许范围 [%g, %g]", path.c_str(),
                     value, minimum, maximum);
            *error = text;
            return false;
        }
        *out = value;
        return true;
    };
    // 整数版本：既要查范围，也要挡住 "3.7" 这种会被悄悄截断的输入
    auto toIntInRange = [&](int* out, int minimum, int maximum) {
        double value = 0.0;
        if (!toNumber(&value)) return false;
        if (value != static_cast<double>(static_cast<long long>(value))) {
            *error = "字段 " + path + " 需要整数，收到 \"" + text_value + "\"";
            return false;
        }
        if (value < minimum || value > maximum) {
            char text[192];
            snprintf(text, sizeof(text), "字段 %s = %g 超出允许范围 [%d, %d]", path.c_str(),
                     value, minimum, maximum);
            *error = text;
            return false;
        }
        *out = static_cast<int>(value);
        return true;
    };
    auto toBool = [&](bool* out) {
        if (text_value == "true" || text_value == "1") {
            *out = true;
            return true;
        }
        if (text_value == "false" || text_value == "0") {
            *out = false;
            return true;
        }
        *error = "字段 " + path + " 需要 true/false，收到 \"" + text_value + "\"";
        return false;
    };

    if (path == "camera.type") {
        if (text_value != "mock" && text_value != "v4l2" && text_value != "playback" &&
            text_value != "daheng") {
            *error = "camera.type 只能是 mock / v4l2 / playback / daheng";
            return false;
        }
        camera.type = text_value;
        return true;
    }
    if (path == "camera.pool_size") {
        return toIntInRange(&camera.pool_size, 2, 32);
    }
    if (path == "camera.queue_size") {
        return toIntInRange(&camera.queue_size, 1, 64);
    }
    if (path == "camera.warmup_frames") {
        return toIntInRange(&camera.warmup_frames, 0, 1000);
    }
    if (path == "camera.v4l2.device") {
        camera.v4l2.device = text_value;
        return true;
    }
    if (path == "camera.v4l2.width") return toDoubleAsU32(&camera.v4l2.width);
    if (path == "camera.v4l2.height") return toDoubleAsU32(&camera.v4l2.height);
    if (path == "camera.v4l2.format") {
        PixelFormat format = PixelFormat::kUnknown;
        if (!parseFormatName(text_value, &format)) {
            *error = "camera.v4l2.format 无法识别 \"" + text_value + "\"";
            return false;
        }
        camera.v4l2.format = format;
        return true;
    }
    if (path == "camera.v4l2.fps") return toDoubleInRange(&camera.v4l2.fps, 0.0, 240.0);
    if (path == "camera.v4l2.exposure_lines") {
        // 上限给得宽：不同 sensor 行时间差异很大，真正的边界由后端 open() 调
        // VIDIOC_S_CTRL 时由驱动卡，这里只挡明显写错的量级（比如把微秒当行填进去）
        return toDoubleInRange(&camera.v4l2.exposure_lines, 0.0, 100000.0);
    }
    if (path == "camera.v4l2.gain") return toDoubleInRange(&camera.v4l2.gain, 0.0, 100.0);
    if (path == "camera.v4l2.hflip") return toBool(&camera.v4l2.hflip);
    if (path == "camera.v4l2.vflip") return toBool(&camera.v4l2.vflip);
    if (path == "camera.daheng.serial") {
        camera.daheng.serial = text_value;
        return true;
    }
    if (path == "camera.daheng.exposure_us") {
        return toDoubleInRange(&camera.daheng.exposure_us, 1.0, 10000000.0);
    }
    if (path == "camera.daheng.gain_db") {
        return toDoubleInRange(&camera.daheng.gain_db, 0.0, 48.0);
    }
    if (path == "camera.daheng.trigger_mode") {
        // 枚举同样要在入口挡住：写错不会立刻报错，但要到相机连上才发现触发没生效
        if (text_value != "off" && text_value != "software" && text_value != "line0") {
            *error = "camera.daheng.trigger_mode 只能是 off / software / line0，收到 \"" +
                     text_value + "\"";
            return false;
        }
        camera.daheng.trigger_mode = text_value;
        return true;
    }
    if (path == "camera.daheng.pixel_format") {
        camera.daheng.pixel_format = text_value;
        return true;
    }
    if (path == "camera.playback.source") {
        camera.playback.source = text_value;
        return true;
    }
    if (path == "camera.playback.fps") {
        return toDoubleInRange(&camera.playback.fps, 0.0, 240.0);
    }
    if (path == "camera.playback.loop") return toBool(&camera.playback.loop);
    if (path == "inspect.delta_e_warn") {
        return toDoubleInRange(&inspect.delta_e_warn, 0.0, 100.0);
    }
    if (path == "inspect.delta_e_fail") {
        // 先考到副本再赋值：这里先写进成员会造成「拒绝了但值已经变了」，
        // PC 界面收到失败响应后，板上实际还在用那个非法值跑。
        double value = 0.0;
        if (!toDoubleInRange(&value, 0.0, 100.0)) return false;
        // 单条下发只改了一个值，改完仍要保证「先警告后判废」成立
        if (value < inspect.delta_e_warn) {
            char text[256];
            snprintf(text, sizeof(text),
                     "inspect.delta_e_fail (%g) 不能小于 delta_e_warn (%g)", value,
                     inspect.delta_e_warn);
            *error = text;
            return false;
        }
        inspect.delta_e_fail = value;
        return true;
    }
    if (path == "inspect.piece_leave_frames") {
        return toIntInRange(&inspect.piece_leave_frames, 1, 10000);
    }
    if (path == "log.dir") {
        log.dir = text_value;
        return true;
    }
    if (path == "log.level") {
        // 枚举必须在入口就挡住：写错级别字符串不会报错，但会导致日志静默全部丢失，
        // 板上排查问题时才发现什么都打不出来
        if (text_value != "debug" && text_value != "info" && text_value != "warn" &&
            text_value != "error") {
            *error = "log.level 只能是 debug / info / warn / error，收到 \"" + text_value +
                     "\"";
            return false;
        }
        log.level = text_value;
        return true;
    }
    if (path == "dump.enabled") return toBool(&dump.enabled);
    if (path == "dump.count") return toIntInRange(&dump.count, 0, 100000);

    *error = "未知配置路径 \"" + path + "\"（拼写要与 config/pdi.json 里的键名一致）";
    return false;
}

// ============================ 加载入口 ============================

bool loadConfig(const string& path, Config* config, string* error) {
    if (config == nullptr) {
        if (error) *error = "输出对象为空";
        return false;
    }
    *config = Config();   // 先归位到默认值：文件里没写的字段保持默认

    JsonValue root;
    string load_error;
    if (!loadJsonFile(path, &root, &load_error)) {
        // 文件不存在 → 用默认配置，不算错误（首次运行、或只想用命令行）
        FILE* probe = fopen(path.c_str(), "rb");
        if (probe == nullptr) {
            PDI_LOGW("config", "配置文件 %s 不存在，使用内置默认值", path.c_str());
            return true;
        }
        fclose(probe);
        if (error) *error = load_error;
        return false;
    }

    string parse_error;
    if (!config->fromJson(root, &parse_error)) {
        if (error) *error = path + " " + parse_error;
        return false;
    }

    PDI_LOGI("config", "已加载 %s（camera.type=%s，pool=%d，queue=%d）", path.c_str(),
             config->camera.type.c_str(), config->camera.pool_size,
             config->camera.queue_size);
    return true;
}

}  // namespace pdi