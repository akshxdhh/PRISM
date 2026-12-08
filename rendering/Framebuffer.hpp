#pragma once

#include "rendering/Texture2D.hpp"
#include "utils/Error.hpp"

#include <cstdint>

namespace prism::rendering {

class Framebuffer {
public:
    Framebuffer() = default;
    ~Framebuffer();

    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;
    Framebuffer(Framebuffer&& other) noexcept;
    Framebuffer& operator=(Framebuffer&& other) noexcept;

    [[nodiscard]] utils::Result<void> resize(int width, int height);
    void destroy() noexcept;

    void bind() const noexcept;
    static void unbind() noexcept;

    [[nodiscard]] std::uint32_t colorTextureId() const noexcept { return colorTexture_.id(); }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] bool isValid() const noexcept { return fboId_ != 0; }

private:
    std::uint32_t fboId_ = 0;
    Texture2D colorTexture_;
    int width_ = 0;
    int height_ = 0;
};

}  // namespace prism::rendering
