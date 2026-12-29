#include "RenderTarget.h"
#include <glad/glad.h>

namespace MapEditor {
namespace Rendering {

bool RenderTarget::resize(int width, int height) {
  return resize(width, height, static_cast<float>(width),
                static_cast<float>(height));
}

bool RenderTarget::resize(int phys_width, int phys_height, float logical_width,
                          float logical_height) {
  if (phys_width <= 0 || phys_height <= 0 || logical_width <= 0.0f ||
      logical_height <= 0.0f) {
    return false;
  }

  // Skip if physical and logical dimensions are unchanged and already valid
  if (phys_width == width_ && phys_height == height_ &&
      logical_width == logical_width_ && logical_height == logical_height_ &&
      framebuffer_.isValid()) {
    return true;
  }

  // Resize framebuffer if physical dimensions changed or not yet created
  if (phys_width != width_ || phys_height != height_ ||
      !framebuffer_.isValid()) {
    if (!framebuffer_.resize(phys_width, phys_height)) {
      return false;
    }
  }

  // Update physical and logical dimensions
  width_ = phys_width;
  height_ = phys_height;
  logical_width_ = logical_width;
  logical_height_ = logical_height;

  // Update projection matrix (orthographic in logical units, origin top-left)
  projection_ = glm::ortho(0.0f, logical_width, logical_height, 0.0f, -1.0f,
                           1.0f);

  // View matrix stays identity for 2D
  view_ = glm::mat4(1.0f);

  return true;
}

void RenderTarget::bind() {
  framebuffer_.bind();
  glViewport(0, 0, width_, height_);
}

void RenderTarget::unbind() { framebuffer_.unbind(); }

GLuint RenderTarget::getTextureId() const {
  return framebuffer_.getTextureId();
}

bool RenderTarget::isValid() const {
  return framebuffer_.isValid() && width_ > 0 && height_ > 0;
}

void RenderTarget::beginPass(const glm::vec4 &clear_color) {
  bind();
  glDisable(GL_SCISSOR_TEST);
  glClearColor(clear_color.r, clear_color.g, clear_color.b, clear_color.a);
  glClear(GL_COLOR_BUFFER_BIT);
}

void RenderTarget::enableBlending() {
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

void RenderTarget::disableBlending() { glDisable(GL_BLEND); }

} // namespace Rendering
} // namespace MapEditor
