#include "common/frame.hpp"

namespace pdi {

const char* to_string(PixelFormat fmt) {
    switch (fmt) {
        case PixelFormat::kUnknown: return "UNKNOWN";
        case PixelFormat::kNV12: return "NV12";
        case PixelFormat::kRGB888: return "RGB888";
        case PixelFormat::kBGR888: return "BGR888";
        case PixelFormat::kGRAY8: return "GRAY8";
        case PixelFormat::kBAYERRG8: return "BAYERRG8";
    }
    return "UNKNOWN";
}

int channelCount(PixelFormat fmt) {
    switch (fmt) {
        case PixelFormat::kRGB888:
        case PixelFormat::kBGR888: return 3;
        case PixelFormat::kGRAY8: return 1;
        default: return 0;   // NV12 / BAYER：不按通道线性访问
    }
}

std::size_t frameBytes(PixelFormat fmt, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return 0;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    switch (fmt) {
        case PixelFormat::kNV12: return pixels * 3 / 2;
        case PixelFormat::kRGB888:
        case PixelFormat::kBGR888: return pixels * 3;
        case PixelFormat::kGRAY8:
        case PixelFormat::kBAYERRG8: return pixels;
        default: return 0;
    }
}

}  // namespace pdi
