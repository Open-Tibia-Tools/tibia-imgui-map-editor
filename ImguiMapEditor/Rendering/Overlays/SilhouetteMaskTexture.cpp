#include "Rendering/Overlays/SilhouetteMaskTexture.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <cstring>

namespace MapEditor::Rendering {

bool SilhouetteMaskTexture::ensureTextureStorage(SDL_GPUDevice *device,
                                                 int width, int height) {
  if (device == nullptr || width <= 0 || height <= 0) {
    return false;
  }
  const uint32_t uw = static_cast<uint32_t>(width);
  const uint32_t uh = static_cast<uint32_t>(height);
  if (tex_.isValid() && tex_.width() == uw && tex_.height() == uh) {
    return true;
  }
  return tex_.create2D(device, uw, uh, SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                       SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

bool SilhouetteMaskTexture::uploadMask(GpuFrameContext &frame_ctx, int width,
                                       int height, const uint8_t *packed_r8,
                                       uint64_t revision) {
  if (width <= 0 || height <= 0 || packed_r8 == nullptr ||
      frame_ctx.device() == nullptr || frame_ctx.commandBuffer() == nullptr ||
      frame_ctx.stagingRing() == nullptr) {
    return false;
  }
  if (revision != 0u && revision == revision_ && width == width_ &&
      height == height_ && tex_.isValid()) {
    return true;
  }
  if (!ensureTextureStorage(frame_ctx.device(), width, height)) {
    return false;
  }

  const uint64_t byte_size_64 =
      static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
  if (byte_size_64 == 0u || byte_size_64 > UINT32_MAX) {
    return false;
  }
  const uint32_t byte_size = static_cast<uint32_t>(byte_size_64);
  const GpuStagingRing::Allocation alloc =
      frame_ctx.stagingRing()->allocate(byte_size, 512u);
  if (!alloc.isValid()) {
    return false;
  }
  std::memcpy(alloc.cpu_ptr, packed_r8, byte_size);

  SDL_GPUTexture *dst_tex = tex_.handle();
  const uint32_t uw = static_cast<uint32_t>(width);
  const uint32_t uh = static_cast<uint32_t>(height);
  frame_ctx.enqueueOverlayUpload(
      [dst_tex, alloc, uw, uh](SDL_GPUCopyPass *copy_pass, GpuStagingRing &) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = alloc.transfer_buffer;
        src.offset = alloc.offset;
        src.pixels_per_row = uw;
        src.rows_per_layer = uh;

        SDL_GPUTextureRegion dst{};
        dst.texture = dst_tex;
        dst.w = uw;
        dst.h = uh;
        dst.d = 1u;
        SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
      });

  width_ = width;
  height_ = height;
  revision_ = revision;
  return true;
}

bool SilhouetteMaskTexture::uploadMask(const GpuDevice &device, int width,
                                       int height, const uint8_t *packed_r8,
                                       uint64_t revision) {
  if (width <= 0 || height <= 0 || packed_r8 == nullptr || !device.isValid()) {
    return false;
  }
  if (revision != 0u && revision == revision_ && width == width_ &&
      height == height_ && tex_.isValid()) {
    return true;
  }
  if (!ensureTextureStorage(device.handle(), width, height)) {
    return false;
  }
  if (!device.uploadTextureImmediate(tex_.handle(), packed_r8,
                                     static_cast<uint32_t>(width),
                                     static_cast<uint32_t>(height), 1u)) {
    return false;
  }

  width_ = width;
  height_ = height;
  revision_ = revision;
  return true;
}

void SilhouetteMaskTexture::shutdown() noexcept {
  tex_.reset();
  width_ = 0;
  height_ = 0;
  revision_ = 0;
}

} // namespace MapEditor::Rendering
