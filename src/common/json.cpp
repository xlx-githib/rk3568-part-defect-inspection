#include "common/json.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

using namespace std;

namespace pdi {

// ============================ JsonValue 取值 ============================

bool JsonValue::asBool(bool fallback) const {
    if (type_ == JsonType::kBool) return bool_value_;
    return fallback;
}

double JsonValue::asNumber(double fallback) const {
    if (type_ == JsonType::kNumber) return number_value_;
    return fallback;
}

int JsonValue::asInt(int fallback) const {
    if (type_ != JsonType::kNumber) return fallback;
    // 四舍五入：配置里写 1.6 时当成 2 比截断成 1 更符合直觉
    return static_cast<int>(number_value_ >= 0 ? number_value_ + 0.5
                                               : number_value_ - 0.5);
}

string JsonValue::asString(const string& fallback) const {
    if (type_ == JsonType::kString) return string_value_;
    return fallback;
}

const JsonValue* JsonValue::find(const string& key) const {
    if (type_ != JsonType::kObject) return nullptr;
    const auto found = object_value_.find(key);
    return found == object_value_.end() ? nullptr : &found->second;
}

const JsonValue* JsonValue::findPath(const string& path) const {
    const JsonValue* current = this;
    size_t begin = 0;
    while (current && begin <= path.size()) {
        const size_t dot = path.find('.', begin);
        const string segment = path.substr(
            begin, dot == string::npos ? string::npos : dot - begin);
        if (segment.empty()) return nullptr;
        current = current->find(segment);
        if (dot == string::npos) break;
        begin = dot + 1;
    }
    return current;
}

size_t JsonValue::size() const {
    if (type_ == JsonType::kArray) return array_value_.size();
    if (type_ == JsonType::kObject) return object_value_.size();
    return 0;
}

const JsonValue* JsonValue::at(size_t index) const {
    if (type_ != JsonType::kArray || index >= array_value_.size()) return nullptr;
    return &array_value_[index];
}

vector<string> JsonValue::keys() const {
    vector<string> result;
    if (type_ != JsonType::kObject) return result;
    result.reserve(object_value_.size());
    // std::map 本身有序，这里顺序就是字典序，方便报错信息可复现
    for (const auto& entry : object_value_) result.push_back(entry.first);
    return result;
}

// ============================ 解析器内部工具 ============================

namespace {

constexpr int kMaxDepth = 64;   // 防止畸形输入把递归栈打穿

// 把 Unicode 码点写成 UTF-8 字节序列，供 \uXXXX 转义使用
void appendUtf8(string* out, unsigned int codepoint) {
    if (codepoint <= 0x7F) {
        out->push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        out->push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        out->push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out->push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

// ============================ 递归下降解析器 ============================

class JsonParser {
public:
    explicit JsonParser(const string& text) : text_(text) {}

    bool parse(JsonValue* out, string* error) {
        skipSpace();
        if (!parseValue(out, 0)) {
            if (error) *error = error_;
            return false;
        }
        skipSpace();
        if (position_ != text_.size()) {
            fail("文件末尾有多余内容");
            if (error) *error = error_;
            return false;
        }
        return true;
    }

private:
    // ---- 基础读取 ----

    bool exhausted() const { return position_ >= text_.size(); }
    char peek() const { return exhausted() ? '\0' : text_[position_]; }

    // 取一个字符并推进行列号。行号用于报错，用户能直接跳过去。
    char take() {
        if (exhausted()) return '\0';
        const char c = text_[position_++];
        if (c == '\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        return c;
    }

    // 跳过空白与 // 行注释。JSON 标准不允许注释，但配置文件里标注单位很有用。
    void skipSpace() {
        while (!exhausted()) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                take();
            } else if (c == '/' && position_ + 1 < text_.size() &&
                       text_[position_ + 1] == '/') {
                while (!exhausted() && peek() != '\n') take();
            } else {
                break;
            }
        }
    }

    // 记录「第 N 行第 M 列：原因」，只保留第一个错误
    bool fail(const string& reason) {
        if (error_.empty()) {
            char prefix[64];
            snprintf(prefix, sizeof(prefix), "第 %d 行第 %d 列：", line_, column_);
            error_ = string(prefix) + reason;
        }
        return false;
    }

    // ---- 核心递归 ----

    // 看第一个字符决定派给谁。嵌套就是靠这里回调和 parseObject/parseArray 互调。
    bool parseValue(JsonValue* out, int depth) {
        if (depth > kMaxDepth) {
            return fail("嵌套层数超过 64，可能有括号没闭合");
        }
        skipSpace();
        if (exhausted()) return fail("内容意外结束，期待一个值");

        const char c = peek();
        if (c == '{') {
            take();
            return parseObject(out, depth);
        }
        if (c == '[') {
            take();
            return parseArray(out, depth);
        }
        if (c == '"') {
            string text;
            if (!parseString(&text)) return false;
            out->type_ = JsonType::kString;
            out->string_value_ = std::move(text);
            return true;
        }
        if (c == 't') return parseLiteral("true", true, out);
        if (c == 'f') return parseLiteral("false", false, out);
        if (c == 'n') return parseNull(out);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);

        char message[64];
        snprintf(message, sizeof(message), "无法识别的字符 '%c'（期待值）", c);
        return fail(message);
    }

    // { "键": 值, "键": 值 }   调用时 '{' 已被吃掉
    bool parseObject(JsonValue* out, int depth) {
        out->type_ = JsonType::kObject;
        skipSpace();
        if (peek() == '}') {
            take();
            return true;
        }
        while (true) {
            skipSpace();
            if (peek() != '"') return fail("对象的键必须是双引号字符串");

            string key;
            if (!parseString(&key)) return false;
            if (out->object_value_.find(key) != out->object_value_.end()) {
                return fail("重复的键 \"" + key + "\"");
            }

            skipSpace();
            if (peek() != ':') return fail("键 \"" + key + "\" 后面缺少 ':'");
            take();

            JsonValue child;
            if (!parseValue(&child, depth + 1)) return false;
            out->object_value_.emplace(std::move(key), std::move(child));

            skipSpace();
            const char c = peek();
            if (c == ',') {
                take();
                continue;
            }
            if (c == '}') {
                take();
                return true;
            }
            return fail("对象里期待 ',' 或 '}'");
        }
    }

    // [ 值, 值 ]   调用时 '[' 已被吃掉
    bool parseArray(JsonValue* out, int depth) {
        out->type_ = JsonType::kArray;
        skipSpace();
        if (peek() == ']') {
            take();
            return true;
        }
        while (true) {
            JsonValue child;
            if (!parseValue(&child, depth + 1)) return false;
            out->array_value_.push_back(std::move(child));

            skipSpace();
            const char c = peek();
            if (c == ',') {
                take();
                continue;
            }
            if (c == ']') {
                take();
                return true;
            }
            return fail("数组里期待 ',' 或 ']'");
        }
    }

    // "文本"   调用时当前字符是起始的双引号
    bool parseString(string* out) {
        take();   // 吃掉起始引号
        while (true) {
            if (exhausted()) return fail("字符串没有闭合（缺少结束的双引号）");
            const char c = take();
            if (c == '"') return true;
            if (c != '\\') {
                // 普通字符原样拷贝（UTF-8 多字节序列也是逐字节拷，不用特殊处理）
                out->push_back(c);
                continue;
            }
            if (exhausted()) return fail("转义符 \\ 后面没有字符");
            const char escape = take();
            switch (escape) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    unsigned int codepoint = 0;
                    for (int index = 0; index < 4; ++index) {
                        if (exhausted()) return fail("\\u 后面需要 4 位十六进制");
                        const int digit = hexDigit(take());
                        if (digit < 0) return fail("\\u 后面需要 4 位十六进制");
                        codepoint = codepoint * 16 + static_cast<unsigned int>(digit);
                    }
                    appendUtf8(out, codepoint);
                    break;
                }
                default: {
                    char message[64];
                    snprintf(message, sizeof(message), "不支持的转义 \\%c", escape);
                    return fail(message);
                }
            }
        }
    }

    // 数字：符号 + 整数 + 可选小数 + 可选指数。交给 strtod 做真正的转换。
    bool parseNumber(JsonValue* out) {
        const size_t start = position_;
        if (peek() == '-') take();
        while (!exhausted() && peek() >= '0' && peek() <= '9') take();
        if (peek() == '.') {
            take();
            while (!exhausted() && peek() >= '0' && peek() <= '9') take();
        }
        if (peek() == 'e' || peek() == 'E') {
            take();
            if (peek() == '+' || peek() == '-') take();
            while (!exhausted() && peek() >= '0' && peek() <= '9') take();
        }
        const string literal = text_.substr(start, position_ - start);
        if (literal.empty()) return fail("数字格式不正确");

        char* end = nullptr;
        const double value = strtod(literal.c_str(), &end);
        if (end == nullptr || *end != '\0') {
            return fail("数字格式不正确：" + literal);
        }
        out->type_ = JsonType::kNumber;
        out->number_value_ = value;
        return true;
    }

    bool parseLiteral(const char* literal, bool value, JsonValue* out) {
        for (const char* cursor = literal; *cursor != '\0'; ++cursor) {
            if (take() != *cursor) return fail(string("期待字面量 ") + literal);
        }
        out->type_ = JsonType::kBool;
        out->bool_value_ = value;
        return true;
    }

    bool parseNull(JsonValue* out) {
        for (const char* cursor = "null"; *cursor != '\0'; ++cursor) {
            if (take() != *cursor) return fail("期待字面量 null");
        }
        out->type_ = JsonType::kNull;
        return true;
    }

    const string& text_;
    size_t position_ = 0;
    int line_ = 1;
    int column_ = 1;
    string error_;
};

// ============================ 对外入口 ============================

bool parseJson(const string& text, JsonValue* out, string* error) {
    if (out == nullptr) {
        if (error) *error = "输出对象为空";
        return false;
    }
    *out = JsonValue();
    JsonParser parser(text);
    return parser.parse(out, error);
}

bool loadJsonFile(const string& path, JsonValue* out, string* error) {
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr) {
        if (error) *error = "无法打开配置文件 " + path;
        return false;
    }
    string text;
    char buffer[4096];
    size_t read_bytes = 0;
    while ((read_bytes = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        text.append(buffer, read_bytes);
    }
    const bool read_ok = ferror(file) == 0;
    fclose(file);
    if (!read_ok) {
        if (error) *error = "读取配置文件失败 " + path;
        return false;
    }

    // 记事本另存为 UTF-8 会加 BOM，去掉，否则第一个字符会被当成非法值
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    string parse_error;
    if (!parseJson(text, out, &parse_error)) {
        if (error) *error = path + " " + parse_error;
        return false;
    }
    return true;
}

}  // namespace pdi