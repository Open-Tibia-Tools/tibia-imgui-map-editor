#pragma once

#include "Core/TextureHandle.h"
#include "Core/UiTextureRegion.h"
#include "Rendering/Core/GpuTexture.h"
#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <cstdint>

namespace MapEditor::Rendering {

class GpuDevice;

/**
 * RAII wrapper for a 2D RGBA8_UNORM SDL_GPU texture.
 * Move-only; automatically releases GPU resources on destruction.
 */
class Texture {
public:
  Texture() noexcept = default;
  Texture(GpuDevice &device, uint32_t width, uint32_t height,
          const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass = nullptr);
  ~Texture();

  Texture(Texture &&other) noexcept;
  Texture &operator=(Texture &&other) noexcept;
  Texture(const Texture &) = delete;
  Texture &operator=(const Texture &) = delete;

  [[nodiscard]] bool create(GpuDevice &device, uint32_t width, uint32_t height,
                            const uint8_t *rgba_data,
                            SDL_GPUCopyPass *copy_pass = nullptr);
  void update(const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass = nullptr);
  void reset() noexcept;
  [[nodiscard]] GpuTextureHandle releaseGpuHandle() noexcept;

  [[nodiscard]] Core::TextureHandle textureHandle() const noexcept {
    return Core::TextureHandle::fromPtr(gpu_texture_.handle());
  }
  [[nodiscard]] Core::UiTextureRegion fullRegion() const noexcept {
    if (!isValid()) {
      return {};
    }
    return Core::UiTextureRegion{
        .texture = textureHandle(),
        .width = static_cast<uint16_t>(std::min<uint32_t>(getWidth(), 0xFFFFu)),
        .height =
            static_cast<uint16_t>(std::min<uint32_t>(getHeight(), 0xFFFFu)),
        .u0 = 0.0f,
        .v0 = 0.0f,
        .u1 = 1.0f,
        .v1 = 1.0f,
    };
  }
  [[nodiscard]] uint64_t id() const noexcept {
    return static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(gpu_texture_.handle()));
  }
  [[nodiscard]] uint32_t getWidth() const noexcept {
    return gpu_texture_.width();
  }
  [[nodiscard]] uint32_t getHeight() const noexcept {
    return gpu_texture_.height();
  }
  [[nodiscard]] bool isValid() const noexcept;

private:
  [[nodiscard]] bool uploadRgba(const uint8_t *rgba_data,
                                SDL_GPUCopyPass *copy_pass);

  GpuTexture gpu_texture_;
  GpuDevice *device_ = nullptr;
};

} // namespace MapEditor::Rendering
