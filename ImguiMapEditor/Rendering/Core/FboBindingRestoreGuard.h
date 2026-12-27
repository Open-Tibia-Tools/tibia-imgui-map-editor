#pragma once

#include <glad/glad.h>

namespace MapEditor::Rendering {

/**
 * RAII guard capturing GL_DRAW_FRAMEBUFFER_BINDING and
 * GL_READ_FRAMEBUFFER_BINDING and restoring them on scope exit.
 *
 * When `retiring_fbo` is non-zero and currently bound, restores binding 0
 * instead of rebinding the deleted framebuffer name.
 */
class FboBindingRestoreGuard {
public:
  explicit FboBindingRestoreGuard(GLuint retiring_fbo = 0) noexcept {
    GLint draw_id = 0;
    GLint read_id = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_id);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_id);
    const auto draw_u = static_cast<GLuint>(draw_id);
    const auto read_u = static_cast<GLuint>(read_id);
    prev_draw_ = (retiring_fbo != 0 && draw_u == retiring_fbo) ? 0u : draw_u;
    prev_read_ = (retiring_fbo != 0 && read_u == retiring_fbo) ? 0u : read_u;
  }

  ~FboBindingRestoreGuard() noexcept {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw_);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read_);
  }

  FboBindingRestoreGuard(const FboBindingRestoreGuard &) = delete;
  FboBindingRestoreGuard &operator=(const FboBindingRestoreGuard &) = delete;

private:
  GLuint prev_draw_ = 0;
  GLuint prev_read_ = 0;
};

} // namespace MapEditor::Rendering
