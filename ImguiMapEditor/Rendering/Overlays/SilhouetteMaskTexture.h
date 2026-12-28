#pragma once

#include "Rendering/Core/GLHandle.h"
#include <cstdint>

namespace MapEditor::Rendering {

/**
 * Lightweight RAII GPU texture slot for a packed GL_R8 silhouette mask.
 * Pure OpenGL (100% ImGui-free). Owned per overlay layer so multiple
 * concurrent silhouettes render through a single shared SilhouetteOverlayRenderer
 * without texture collisions or redundant uploads during 60 FPS pulsing.
 */
class SilhouetteMaskTexture {
public:
  SilhouetteMaskTexture() = default;
  ~SilhouetteMaskTexture() = default;

  SilhouetteMaskTexture(const SilhouetteMaskTexture &) = delete;
  SilhouetteMaskTexture &operator=(const SilhouetteMaskTexture &) = delete;
  SilhouetteMaskTexture(SilhouetteMaskTexture &&) noexcept = default;
  SilhouetteMaskTexture &operator=(SilhouetteMaskTexture &&) noexcept = default;

  /**
   * Upload a packed R8 mask. Skips GPU upload when revision != 0 matches the
   * currently uploaded revision and dimensions. Safe no-op (returns false) in
   * headless environments without an OpenGL context.
   */
  bool uploadMask(int width, int height, const uint8_t *packed_r8,
                  uint64_t revision);

  void reset() noexcept;

  [[nodiscard]] bool hasMask() const noexcept {
    return tex_.isValid() && width_ > 0 && height_ > 0;
  }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }
  [[nodiscard]] uint64_t revision() const noexcept { return revision_; }
  [[nodiscard]] GLuint handle() const noexcept { return tex_.get(); }

private:
  DeferredTextureHandle tex_;
  int width_ = 0;
  int height_ = 0;
  int alloc_width_ = 0;
  int alloc_height_ = 0;
  uint64_t revision_ = 0;
};

} // namespace MapEditor::Rendering
