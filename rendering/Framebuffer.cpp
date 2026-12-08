#include "rendering/Framebuffer.hpp"

#include <glad/gl.h>

#include <utility>

namespace prism::rendering {

Framebuffer::~Framebuffer() {
    destroy();
}

Framebuffer::Framebuffer(Framebuffer&& other) noexcept
    : fboId_(std::exchange(other.fboId_, 0)),
      colorTexture_(std::move(other.colorTexture_)),
      width_(std::exchange(other.width_, 0)),
      height_(std::exchange(other.height_, 0)) {}

Framebuffer& Framebuffer::operator=(Framebuffer&& other) noexcept {
    if (this != &other) {
        destroy();
        fboId_ = std::exchange(other.fboId_, 0);
        colorTexture_ = std::move(other.colorTexture_);
        width_ = std::exchange(other.width_, 0);
        height_ = std::exchange(other.height_, 0);
    }
    return *this;
}

utils::Result<void> Framebuffer::resize(int width, int height) {
    if (width <= 0 || height <= 0) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "Framebuffer dimensions must be positive",
            .context = "Framebuffer::resize"
        };
    }

    if (fboId_ != 0 && width == width_ && height == height_) {
        return utils::Result<void>::ok();
    }

    GLint maxTexSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexSize);
    if (maxTexSize > 0 && (width > maxTexSize || height > maxTexSize)) {
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "Requested framebuffer dimensions exceed GPU max texture size",
            .context = "Framebuffer::resize"
        };
    }

    // Clear stale error flags before attempting GPU allocation
    while (glGetError() != GL_NO_ERROR) {}

    if (fboId_ == 0) {
        glGenFramebuffers(1, &fboId_);
    }

    colorTexture_.createEmptyRGBA8(width, height);
    const GLenum allocErr = glGetError();
    if (allocErr == GL_OUT_OF_MEMORY || !colorTexture_.isValid()) {
        destroy();
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "GPU out of memory allocating framebuffer texture",
            .context = "Framebuffer::resize"
        };
    }

    glBindFramebuffer(GL_FRAMEBUFFER, fboId_);
    glFramebufferTexture2D(
        GL_FRAMEBUFFER,
        GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D,
        colorTexture_.id(),
        0
    );

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        destroy();
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "Incomplete OpenGL framebuffer",
            .context = "Framebuffer::resize"
        };
    }

    width_ = width;
    height_ = height;
    return utils::Result<void>::ok();
}

void Framebuffer::destroy() noexcept {
    if (fboId_ != 0) {
        glDeleteFramebuffers(1, &fboId_);
        fboId_ = 0;
    }
    colorTexture_.destroy();
    width_ = 0;
    height_ = 0;
}

void Framebuffer::bind() const noexcept {
    glBindFramebuffer(GL_FRAMEBUFFER, fboId_);
    glViewport(0, 0, width_, height_);
}

void Framebuffer::unbind() noexcept {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace prism::rendering
