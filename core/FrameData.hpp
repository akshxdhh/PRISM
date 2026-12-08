#pragma once

#include <cstdint>
#include <vector>

namespace prism::core {

enum class PixelFormat {
    RGBA8 = 0,
    RGB24
};

struct VideoFrame {
    int width = 0;
    int height = 0;
    double ptsSeconds = 0.0;
    double durationSeconds = 0.0;
    std::uint64_t frameIndex = 0;
    std::uint64_t generation = 0;
    PixelFormat format = PixelFormat::RGBA8;
    std::vector<std::uint8_t> pixels;

    [[nodiscard]] bool empty() const noexcept {
        return width <= 0 || height <= 0 || pixels.empty();
    }

    [[nodiscard]] std::size_t expectedByteCount() const noexcept {
        const std::size_t channels = (format == PixelFormat::RGBA8) ? 4u : 3u;
        return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * channels;
    }
};

struct AsciiCell {
    char glyph = ' ';
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t bgR = 0;
    std::uint8_t bgG = 0;
    std::uint8_t bgB = 0;
};

struct AsciiFrame {
    int columns = 0;
    int rows = 0;
    double ptsSeconds = 0.0;
    std::vector<AsciiCell> cells;

    [[nodiscard]] bool empty() const noexcept {
        return columns <= 0 || rows <= 0 || cells.empty();
    }
};

}  // namespace prism::core
