#include "common/frame.hpp"

using namespace std;

namespace pdi {

// 注意：不能叫 to_string —— 标准库已经有 std::to_string，
// 同名会把 std::to_string(int) 遮住，调用处会莫名其妙编不过
const char* pixelFormatName(PixelFormat format) {
    switch (format) {
        case PixelFormat::kUnknown: return "UNKNOWN";
        case PixelFormat::kNV12: return "NV12";
        case PixelFormat::kRGB888: return "RGB888";
        case PixelFormat::kBGR888: return "BGR888";
        case PixelFormat::kGRAY8: return "GRAY8";
        case PixelFormat::kBAYERRG8: return "BAYERRG8";
    }
    return "UNKNOWN";
}

int channelCount(PixelFormat format) {
    switch (format) {
        case PixelFormat::kRGB888:
        case PixelFormat::kBGR888: return 3;
        case PixelFormat::kGRAY8: return 1;
        default: return 0;   // NV12 / BAYER：不按通道线性访问
    }
}

size_t frameBytes(PixelFormat format, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return 0;
    const size_t pixel_count = static_cast<size_t>(width) * height;
    switch (format) {
        case PixelFormat::kNV12: return pixel_count * 3 / 2;
        case PixelFormat::kRGB888:
        case PixelFormat::kBGR888: return pixel_count * 3;
        case PixelFormat::kGRAY8:
        case PixelFormat::kBAYERRG8: return pixel_count;
        default: return 0;
    }
}

}  // namespace pdi
