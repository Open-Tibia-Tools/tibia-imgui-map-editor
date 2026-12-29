#pragma once
#include "Framebuffer.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace MapEditor {
namespace Rendering {

/**
 * Manages render-to-texture output with automatic viewport handling.
 * Encapsulates Framebuffer + projection matrix + viewport state.
 *
 * Provides a clean RAII wrapper that combines:
 * - Framebuffer management (resize, bind/unbind)
 * - Orthographic projection matrix calculation
 * - Viewport dimensions tracking
 */
class RenderTarget {
public:
  RenderTarget() = default;
  ~RenderTarget() = default;

  // Non-copyable, movable
  RenderTarget(const RenderTarget &) = delete;
  RenderTarget &operator=(const RenderTarget &) = delete;
  RenderTarget(RenderTarget &&) noexcept = default;
  RenderTarget &operator=(RenderTarget &&) noexcept = default;

  /**
   * Resize the render target. Creates/recreates framebuffer if needed.
   * Also updates the projection matrix.
   * @return true if successful
   */
  bool resize(int width, int height);

  /**
   * Resize the render target with separate physical pixel dimensions and
   * logical orthographic projection bounds (for HiDPI framebuffer scaling).
   * @return true if successful
   */
  bool resize(int phys_width, int phys_height, float logical_width,
              float logical_height);

  /**
   * Bind this render target for rendering.
   * Also sets the OpenGL viewport to match dimensions.
   */
  void bind();

  /**
   * Unbind (return to default framebuffer).
   */
  void unbind();

  /**
   * Begin a render pass: bind, clear viewport with given color.
   * Disables scissor test and clears color buffer.
   */
  void beginPass(const glm::vec4 &clear_color);

  /**
   * Enable alpha blending (SRC_ALPHA, ONE_MINUS_SRC_ALPHA).
   */
  void enableBlending();

  /**
   * Disable blending.
   */
  void disableBlending();

  // Getters (all const-correct)
  GLuint getTextureId() const;
  int getWidth() const { return width_; }
  int getHeight() const { return height_; }
  float getLogicalWidth() const noexcept { return logical_width_; }
  float getLogicalHeight() const noexcept { return logical_height_; }
  bool isValid() const;

  /**
   * Get the orthographic projection matrix for this render target.
   * Origin at top-left, Y increases downward.
   */
  const glm::mat4 &getProjection() const { return projection_; }

  /**
   * Get the view matrix (identity for 2D rendering).
   */
  const glm::mat4 &getView() const { return view_; }

private:
  Framebuffer framebuffer_;
  glm::mat4 projection_{1.0f};
  glm::mat4 view_{1.0f};
  int width_ = 0;
  int height_ = 0;
  float logical_width_ = 0.0f;
  float logical_height_ = 0.0f;
};

} // namespace Rendering
} // namespace MapEditor
