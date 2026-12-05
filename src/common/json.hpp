#pragma once
// 极简 JSON 解析器（只读，不写）
//
// 为什么不引 nlohmann/json：
//   1. 项目定位是「零第三方依赖」，配置格式又完全由我们自己定义，
//      没必要把整份 JSON 规范搬进来；
//   2. 板端是老 GCC（Buildroot），编译 nlohmann 那个头文件要十几秒，
//      每次全量编译都要付这个代价；
//   3. 自己写才能报出「第 12 行第 20 列：期望 ',' 或 '}'」这种人话，
//      通用库的模板报错新手基本看不懂。
//
// 实现方式是教科书式的「递归下降」：
//   parseValue() 看第一个字符派活 → 遇到 '{' 调 parseObject()，
//   遇到 '[' 调 parseArray()，而 parseObject() 内部解析每个值时
//   又调回 parseValue()。就这一条递归，任意深度的嵌套都自动支持。
//
// 有意不支持的东西（配置里用不到）：
//   - 代理对（\uD800 之类），\uXXXX 只处理 BMP 内码点
//   - 流式解析（配置文件才几 KB，一次读进内存）
//   - 序列化（配置只读不写，界面改参数走「下发覆盖」而非回写文件）
// 额外放宽的东西：
//   - 允许 // 行注释，方便在配置里标注单位与取值范围
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace pdi {

enum class JsonType { kNull, kBool, kNumber, kString, kArray, kObject };

class JsonValue {
public:
    JsonValue() = default;

    JsonType type() const { return type_; }
    bool isNull() const { return type_ == JsonType::kNull; }
    bool isBool() const { return type_ == JsonType::kBool; }
    bool isNumber() const { return type_ == JsonType::kNumber; }
    bool isString() const { return type_ == JsonType::kString; }
    bool isArray() const { return type_ == JsonType::kArray; }
    bool isObject() const { return type_ == JsonType::kObject; }

    // 下面四个 as* 都带 fallback：类型不符时返回 fallback 而不是抛异常。
    // 配置读取走的是「查类型 → 报错」的路径，as* 只负责取值。
    bool asBool(bool fallback = false) const;
    double asNumber(double fallback = 0.0) const;
    int asInt(int fallback = 0) const;
    std::string asString(const std::string& fallback = std::string()) const;

    // 取子节点；键不存在（或自己不是对象）返回 nullptr
    const JsonValue* find(const std::string& key) const;

    // 按 "camera.v4l2.exposure_lines" 点分路径取，逐层 find
    const JsonValue* findPath(const std::string& path) const;

    // 数组元素个数 / 对象键个数；其它类型返回 0
    std::size_t size() const;

    // 数组按下标取；越界返回 nullptr
    const JsonValue* at(std::size_t index) const;

    // 对象键列表（按字典序，保证遍历顺序确定）
    std::vector<std::string> keys() const;

private:
    friend class JsonParser;

    JsonType type_ = JsonType::kNull;
    bool bool_value_ = false;
    double number_value_ = 0.0;
    std::string string_value_;
    std::vector<JsonValue> array_value_;
    std::map<std::string, JsonValue> object_value_;
};

// 解析一段文本。失败返回 false，error 里带「第 N 行第 M 列」与原因。
bool parseJson(const std::string& text, JsonValue* out, std::string* error);

// 读文件并解析。额外容忍 UTF-8 BOM（Windows 记事本另存会加）。
bool loadJsonFile(const std::string& path, JsonValue* out, std::string* error);

}  // namespace pdi