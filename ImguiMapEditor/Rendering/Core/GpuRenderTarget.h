#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

namespace MapEditor::Rendering {

class GpuRenderTarget {
public:
  static constexpr SDL_GPUTextureFormat FORMAT =
      SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

  explicit GpuRenderTarget(SDL_GPUDevice *device = nullptr) noexcept
      : device_(device) {}
  ~GpuRenderTarget() = default;

  GpuRenderTarget(const GpuRenderTarget &) = delete;
  GpuRenderTarget &operator=(const GpuRenderTarget &) = delete;
  GpuRenderTarget(GpuRenderTarget &&) noexcept = default;
  GpuRenderTarget &operator=(GpuRenderTarget &&) noexcept = default;

  void setDevice(SDL_GPUDevice *device) noexcept;
  void setClearColorHint(float r, float g, float b, float a) noexcept;

  [[nodiscard]] bool resize(int width, int height);
  [[nodiscard]] bool resize(int phys_width, int phys_height,
                            float logical_width, float logical_height);
  [[nodiscard]] bool resize(SDL_GPUDevice *device, int width, int height);
  [[nodiscard]] bool resize(SDL_GPUDevice *device, int phys_width,
                            int phys_height, float logical_width,
                            float logical_height);

  void reset() noexcept;

  [[nodiscard]] SDL_GPUTexture *texture() const noexcept {
    return texture_.get();
  }
  [[nodiscard]] SDL_GPUTextureFormat format() const noexcept { return FORMAT; }
  [[nodiscard]] int getWidth() const noexcept { return phys_w_; }
  [[nodiscard]] int getHeight() const noexcept { return phys_h_; }
  [[nodiscard]] float getLogicalWidth() const noexcept { return logical_w_; }
  [[nodiscard]] float getLogicalHeight() const noexcept { return logical_h_; }
  [[nodiscard]] bool isValid() const noexcept {
    return texture_.isValid() && phys_w_ > 0 && phys_h_ > 0;
  }

  [[nodiscard]] const glm::mat4 &getProjection() const noexcept {
    return projection_;
  }
  [[nodiscard]] const glm::mat4 &getView() const noexcept { return view_; }

  [[nodiscard]] SDL_GPUColorTargetInfo
  makeClearColorTargetInfo(float r, float g, float b, float a,
                           bool cycle = true) const noexcept;
  [[nodiscard]] SDL_GPUColorTargetInfo
  makeLoadColorTargetInfo() const noexcept;

private:
  SDL_GPUDevice *device_ = nullptr;
  GpuTextureHandle texture_;
  glm::mat4 projection_{1.0f};
  glm::mat4 view_{1.0f};
  int phys_w_ = 0;
  int phys_h_ = 0;
  float logical_w_ = 0.0f;
  float logical_h_ = 0.0f;
  SDL_FColor clear_color_hint_{0.0f, 0.0f, 0.0f, 1.0f};
};

} // namespace MapEditor::Rendering
