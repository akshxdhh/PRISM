#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace prism::rendering {

class Texture2D {
public:
    Texture2D() = default;
    ~Texture2D();

    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;
    Texture2D(Texture2D&& other) noexcept;
    Texture2D& operator=(Texture2D&& other) noexcept;

    void createEmptyRGBA8(int width, int height);
    void uploadRGBA8(int width, int height, const std::uint8_t* data);
    void destroy() noexcept;

    void bind(std::uint32_t unit = 0) const noexcept;

    [[nodiscard]] std::uint32_t id() const noexcept { return textureId_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] bool isValid() const noexcept { return textureId_ != 0; }

private:
    std::uint32_t textureId_ = 0;
    int width_ = 0;
    int height_ = 0;
    std::array<std::uint32_t, 2> pboIds_{0, 0};
    int pboIndex_ = 0;
};

}  // namespace prism::rendering
