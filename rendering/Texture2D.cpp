#include "rendering/Texture2D.hpp"

#include <glad/gl.h>

#include <cstring>
#include <utility>

namespace prism::rendering {

Texture2D::~Texture2D() {
    destroy();
}

Texture2D::Texture2D(Texture2D&& other) noexcept
    : textureId_(std::exchange(other.textureId_, 0)),
      width_(std::exchange(other.width_, 0)),
      height_(std::exchange(other.height_, 0)),
      pboIds_(std::exchange(other.pboIds_, std::array<std::uint32_t, 2>{0, 0})),
      pboIndex_(std::exchange(other.pboIndex_, 0)) {}

Texture2D& Texture2D::operator=(Texture2D&& other) noexcept {
    if (this != &other) {
        destroy();
        textureId_ = std::exchange(other.textureId_, 0);
        width_ = std::exchange(other.width_, 0);
        height_ = std::exchange(other.height_, 0);
        pboIds_ = std::exchange(other.pboIds_, std::array<std::uint32_t, 2>{0, 0});
        pboIndex_ = std::exchange(other.pboIndex_, 0);
    }
    return *this;
}

void Texture2D::createEmptyRGBA8(int width, int height) {
    uploadRGBA8(width, height, nullptr);
}

void Texture2D::uploadRGBA8(int width, int height, const std::uint8_t* data) {
    if (width <= 0 || height <= 0) {
        return;
    }

    if (textureId_ == 0) {
        glGenTextures(1, &textureId_);
    }

    glBindTexture(GL_TEXTURE_2D, textureId_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    if (width != width_ || height != height_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        width_ = width;
        height_ = height;
    } else if (data != nullptr) {
        if (pboIds_[0] == 0) {
            glGenBuffers(2, pboIds_.data());
        }

        const GLsizeiptr byteCount = static_cast<GLsizeiptr>(width) * static_cast<GLsizeiptr>(height) * 4;
        const std::uint32_t activePbo = pboIds_[static_cast<std::size_t>(pboIndex_)];

        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, activePbo);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, byteCount, nullptr, GL_STREAM_DRAW);
        void* mapped = glMapBufferRange(
            GL_PIXEL_UNPACK_BUFFER,
            0,
            byteCount,
            GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT
        );
        if (mapped != nullptr) {
            std::memcpy(mapped, data, static_cast<std::size_t>(byteCount));
            glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            pboIndex_ = 1 - pboIndex_;
        } else {
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, data);
        }
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }

    glBindTexture(GL_TEXTURE_2D, 0);
}

void Texture2D::destroy() noexcept {
    if (pboIds_[0] != 0 || pboIds_[1] != 0) {
        glDeleteBuffers(2, pboIds_.data());
        pboIds_ = {0, 0};
    }
    pboIndex_ = 0;
    if (textureId_ != 0) {
        glDeleteTextures(1, &textureId_);
        textureId_ = 0;
    }
    width_ = 0;
    height_ = 0;
}

void Texture2D::bind(std::uint32_t unit) const noexcept {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, textureId_);
}

}  // namespace prism::rendering
