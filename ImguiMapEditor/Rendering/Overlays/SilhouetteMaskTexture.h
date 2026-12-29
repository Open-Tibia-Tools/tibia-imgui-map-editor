#pragma once

#include "Rendering/Core/GpuTexture.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuFrameContext;

/**
 * Lightweight RAII GPU texture slot for a packed R8_UNORM silhouette mask.
 * Pure SDL_GPU (100% ImGui-free). Owned per overlay layer so multiple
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
   * Queue a deferred packed R8 mask upload onto `frame_ctx`. Skips upload when
   * `revision != 0` matches the currently uploaded revision and dimensions.
   */
  [[nodiscard]] bool uploadMask(GpuFrameContext &frame_ctx, int width,
                                int height, const uint8_t *packed_r8,
                                uint64_t revision);

  /**
   * Immediate packed R8 mask upload via `device` (useful in standalone tests).
   */
  [[nodiscard]] bool uploadMask(const GpuDevice &device, int width, int height,
                                const uint8_t *packed_r8, uint64_t revision);

  void shutdown() noexcept;
  void reset() noexcept { shutdown(); }

  [[nodiscard]] bool hasMask() const noexcept {
    return tex_.isValid() && width_ > 0 && height_ > 0;
  }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }
  [[nodiscard]] uint64_t revision() const noexcept { return revision_; }
  [[nodiscard]] SDL_GPUTexture *handle() const noexcept {
    return tex_.handle();
  }

private:
  [[nodiscard]] bool ensureTextureStorage(SDL_GPUDevice *device, int width,
                                          int height);

  GpuTexture tex_;
  int width_ = 0;
  int height_ = 0;
  uint64_t revision_ = 0;
};

} // namespace MapEditor::Rendering
