#pragma once

#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;

namespace GpuReadback {

[[nodiscard]] bool downloadTextureRgba(GpuDevice &device,
                                       SDL_GPUTexture *texture, uint32_t width,
                                       uint32_t height,
                                       std::vector<uint8_t> &out_rgba,
                                       uint32_t layer = 0,
                                       uint32_t mip_level = 0);

[[nodiscard]] bool downloadTextureRgba(SDL_GPUDevice *device,
                                       SDL_GPUTexture *texture, uint32_t width,
                                       uint32_t height,
                                       std::vector<uint8_t> &out_rgba,
                                       uint32_t layer = 0,
                                       uint32_t mip_level = 0);

} // namespace GpuReadback

} // namespace MapEditor::Rendering
