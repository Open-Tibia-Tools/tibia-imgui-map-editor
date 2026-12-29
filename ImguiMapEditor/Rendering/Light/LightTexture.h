#pragma once

#include "Rendering/Core/GpuTexture.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <glm/vec2.hpp>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuStagingRing;

/**
 * Manages the light map GPU texture with monotonic 256-aligned backing storage
 * to avoid reallocations during zoom changes and support dirty sub-rectangle
 * uploads during brush edits.
 */
class LightTexture {
public:
  LightTexture() noexcept = default;
  ~LightTexture() = default;

  LightTexture(const LightTexture &) = delete;
  LightTexture &operator=(const LightTexture &) = delete;
  LightTexture(LightTexture &&) noexcept = default;
  LightTexture &operator=(LightTexture &&) noexcept = default;

  [[nodiscard]] bool initialize(GpuDevice &device);
  [[nodiscard]] bool initialize(SDL_GPUDevice *device);
  void shutdown() noexcept;

  bool upload(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
              const std::vector<uint8_t> &buffer, int width, int height);
  bool upload(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
              const uint8_t *rgba_data, int width, int height);

  bool upload(GpuDevice &device, const std::vector<uint8_t> &buffer,
              int width, int height);
  bool upload(GpuDevice &device, const uint8_t *rgba_data, int width,
              int height);

  bool uploadSubRect(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
                     const uint8_t *rgba_data, int x, int y, int w, int h);
  bool uploadSubRect(GpuDevice &device, const uint8_t *rgba_data, int x, int y,
                     int w, int h);

  [[nodiscard]] SDL_GPUTexture *handle() const noexcept {
    return texture_.handle();
  }
  [[nodiscard]] bool isValid() const noexcept {
    return texture_.isValid() && width_ > 0 && height_ > 0;
  }

  [[nodiscard]] int getWidth() const noexcept { return width_; }
  [[nodiscard]] int getHeight() const noexcept { return height_; }
  [[nodiscard]] int getAllocWidth() const noexcept { return alloc_width_; }
  [[nodiscard]] int getAllocHeight() const noexcept { return alloc_height_; }

  [[nodiscard]] glm::vec2 getUvScale() const noexcept {
    if (alloc_width_ <= 0 || alloc_height_ <= 0) {
      return {1.0f, 1.0f};
    }
    return {static_cast<float>(width_) / static_cast<float>(alloc_width_),
            static_cast<float>(height_) / static_cast<float>(alloc_height_)};
  }

  [[nodiscard]] glm::vec2 getUvMin() const noexcept {
    if (alloc_width_ <= 0 || alloc_height_ <= 0) {
      return {0.0f, 0.0f};
    }
    return {0.5f / static_cast<float>(alloc_width_),
            0.5f / static_cast<float>(alloc_height_)};
  }

  [[nodiscard]] glm::vec2 getUvMax() const noexcept {
    if (alloc_width_ <= 0 || alloc_height_ <= 0 || width_ <= 0 ||
        height_ <= 0) {
      return {1.0f, 1.0f};
    }
    return {(static_cast<float>(width_) - 0.5f) /
                static_cast<float>(alloc_width_),
            (static_cast<float>(height_) - 0.5f) /
                static_cast<float>(alloc_height_)};
  }

private:
  [[nodiscard]] bool ensureStorage(int width, int height);
  [[nodiscard]] bool stageAndUploadRect(SDL_GPUCopyPass *copy_pass,
                                        GpuStagingRing &staging,
                                        const uint8_t *rgba_data, int x, int y,
                                        int w, int h);
  [[nodiscard]] bool immediateUploadRect(SDL_GPUDevice *device,
                                         const uint8_t *rgba_data, int x, int y,
                                         int w, int h);

  SDL_GPUDevice *device_ = nullptr;
  GpuTexture texture_;
  int width_ = 0;
  int height_ = 0;
  int alloc_width_ = 0;
  int alloc_height_ = 0;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
