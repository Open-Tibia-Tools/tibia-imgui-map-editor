#pragma once

#include "Core/TextureHandle.h"
#include "Rendering/Core/GpuTexture.h"
#include <SDL3/SDL_gpu.h>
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
  ~Texture() = default;

  Texture(Texture &&other) noexcept;
  Texture &operator=(Texture &&other) noexcept;
  Texture(const Texture &) = delete;
  Texture &operator=(const Texture &) = delete;

  [[nodiscard]] bool create(GpuDevice &device, uint32_t width, uint32_t height,
                            const uint8_t *rgba_data,
                            SDL_GPUCopyPass *copy_pass = nullptr);
  void update(const uint8_t *rgba_data, SDL_GPUCopyPass *copy_pass = nullptr);
  void reset() noexcept;

  [[nodiscard]] Core::TextureHandle textureHandle() const noexcept {
    return Core::TextureHandle::fromPtr(gpu_texture_.handle());
  }
  [[nodiscard]] SDL_GPUTexture *gpuHandle() const noexcept {
    return gpu_texture_.handle();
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
