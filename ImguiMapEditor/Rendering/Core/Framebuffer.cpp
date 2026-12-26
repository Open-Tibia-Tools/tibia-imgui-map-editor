#include "Framebuffer.h"
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

Framebuffer::~Framebuffer() {
    cleanup();
}

Framebuffer::Framebuffer(Framebuffer&& other) noexcept
    : fbo_(other.fbo_)
    , color_texture_(other.color_texture_)
    , width_(other.width_)
    , height_(other.height_)
{
    other.fbo_ = 0;
    other.color_texture_ = 0;
    other.width_ = 0;
    other.height_ = 0;
}

Framebuffer& Framebuffer::operator=(Framebuffer&& other) noexcept {
    if (this != &other) {
        cleanup();
        fbo_ = other.fbo_;
        color_texture_ = other.color_texture_;
        width_ = other.width_;
        height_ = other.height_;
        other.fbo_ = 0;
        other.color_texture_ = 0;
        other.width_ = 0;
        other.height_ = 0;
    }
    return *this;
}

void Framebuffer::cleanup() {
    if (color_texture_) {
        glDeleteTextures(1, &color_texture_);
        color_texture_ = 0;
    }
    if (fbo_) {
        glDeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
    }
    width_ = 0;
    height_ = 0;
}

bool Framebuffer::resize(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width == width_ && height == height_ && fbo_ != 0) return true;

    const GLuint old_fbo = fbo_;
    struct FboBindingRestoreGuard {
        GLuint prev_draw = 0;
        GLuint prev_read = 0;
        explicit FboBindingRestoreGuard(GLuint retiring_fbo) {
            GLint draw_id = 0;
            GLint read_id = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_id);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_id);
            const auto draw_u = static_cast<GLuint>(draw_id);
            const auto read_u = static_cast<GLuint>(read_id);
            // If this FBO itself was bound during resize, do not rebind its deleted name.
            prev_draw = (retiring_fbo != 0 && draw_u == retiring_fbo) ? 0u : draw_u;
            prev_read = (retiring_fbo != 0 && read_u == retiring_fbo) ? 0u : read_u;
        }
        ~FboBindingRestoreGuard() {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read);
        }
    } fbo_guard(old_fbo);

    cleanup();

    width_ = width;
    height_ = height;

    // Create framebuffer
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);

    // Create color texture
    glGenTextures(1, &color_texture_);
    glBindTexture(GL_TEXTURE_2D, color_texture_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // Attach texture to framebuffer
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_texture_, 0);

    // Check completeness
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        spdlog::error("Framebuffer is not complete!");
        cleanup();
        return false;
    }

    spdlog::debug("Framebuffer created: {}x{}", width, height);
    return true;
}

void Framebuffer::bind() {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, width_, height_);
}

void Framebuffer::unbind() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

} // namespace Rendering
} // namespace MapEditor
