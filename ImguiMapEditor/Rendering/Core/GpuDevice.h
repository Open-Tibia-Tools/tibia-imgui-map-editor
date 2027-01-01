#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Rendering {

class SpriteUploadStager;

class GpuDevice {
public:
  struct Options {
    bool debug_mode = false;
    std::string driver_name;
  };

  GpuDevice() noexcept;
  ~GpuDevice();

  GpuDevice(const GpuDevice &) = delete;
  GpuDevice &operator=(const GpuDevice &) = delete;
  GpuDevice(GpuDevice &&other) noexcept;
  GpuDevice &operator=(GpuDevice &&other) noexcept;

  [[nodiscard]] bool initialize();
  [[nodiscard]] bool initialize(const Options &options);
  void shutdown() noexcept;

  [[nodiscard]] SDL_GPUDevice *handle() const noexcept { return device_; }
  [[nodiscard]] bool isValid() const noexcept { return device_ != nullptr; }
  [[nodiscard]] explicit operator bool() const noexcept { return isValid(); }

  [[nodiscard]] std::string_view getDriverName() const noexcept;
  [[nodiscard]] SDL_GPUShaderFormat getShaderFormats() const noexcept;
  bool waitForIdle() const noexcept;

  static constexpr size_t kDeferredRingSlots = 3u;
  void deferReleaseTexture(GpuTextureHandle &&texture) noexcept;
  void advanceFrameAndCollectDeferred() noexcept;
  void flushDeferredReleases() noexcept;
  [[nodiscard]] size_t pendingDeferredTextureCount() const noexcept;
  [[nodiscard]] uint64_t frameEpoch() const noexcept { return frame_epoch_; }

  bool beginFrameTextureUploads();
  [[nodiscard]] bool isFrameTextureUploadsOpen() const noexcept {
    return frame_texture_uploads_open_;
  }
  [[nodiscard]] bool hasPendingFrameTextureUploads() const noexcept;
  void flushFrameTextureUploads(SDL_GPUCopyPass *copy_pass);
  void endFrameTextureUploads() noexcept;

  [[nodiscard]] bool uploadOrStageTexture(SDL_GPUTexture *texture,
                                          const void *data, uint32_t width,
                                          uint32_t height,
                                          uint32_t bytes_per_pixel = 4,
                                          uint32_t layer = 0,
                                          uint32_t mip_level = 0,
                                          uint32_t x = 0, uint32_t y = 0);

  [[nodiscard]] SDL_GPUSampler *nearestClamp() const noexcept {
    return nearest_clamp_.get();
  }
  [[nodiscard]] SDL_GPUSampler *linearClamp() const noexcept {
    return linear_clamp_.get();
  }
  [[nodiscard]] SDL_GPUSampler *atlasMipClamp() const noexcept {
    return atlas_mip_clamp_.get();
  }

  [[nodiscard]] bool uploadBufferImmediate(SDL_GPUBuffer *buffer,
                                           const void *data,
                                           uint32_t size_bytes,
                                           uint32_t dst_offset = 0) const;

  [[nodiscard]] bool uploadTextureImmediate(SDL_GPUTexture *texture,
                                            const void *data, uint32_t width,
                                            uint32_t height,
                                            uint32_t bytes_per_pixel = 4,
                                            uint32_t layer = 0,
                                            uint32_t mip_level = 0,
                                            uint32_t x = 0,
                                            uint32_t y = 0) const;

  [[nodiscard]] bool uploadTextureImmediate(const SDL_GPUTextureRegion &region,
                                            const void *data,
                                            uint32_t size_bytes,
                                            uint32_t pixels_per_row = 0,
                                            uint32_t rows_per_layer = 0) const;

private:
  [[nodiscard]] bool createSharedSamplers();

  SDL_GPUDevice *device_ = nullptr;
  GpuSampler nearest_clamp_;
  GpuSampler linear_clamp_;
  GpuSampler atlas_mip_clamp_;
  std::array<std::vector<GpuTextureHandle>, kDeferredRingSlots>
      deferred_textures_{};
  std::unique_ptr<SpriteUploadStager> frame_texture_stager_;
  bool frame_texture_uploads_open_ = false;
  uint64_t frame_epoch_ = 0u;
};

} // namespace MapEditor::Rendering
