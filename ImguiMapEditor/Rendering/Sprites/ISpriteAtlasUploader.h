#pragma once

#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>

namespace MapEditor::Rendering {

struct AtlasRegion;

/**
 * Abstract interface for staging/uploading decoded sprites to the texture
 * atlas and updating the GPU sprite LUT.
 */
class ISpriteAtlasUploader {
public:
  virtual ~ISpriteAtlasUploader() = default;

  [[nodiscard]] virtual bool beginBatch() = 0;

  [[nodiscard]] virtual const AtlasRegion *
  uploadSprite(uint32_t sprite_id, const uint8_t *rgba_data, uint32_t width,
               uint32_t height, SDL_GPUCopyPass *copy_pass = nullptr) = 0;

  virtual size_t flush(SDL_GPUCopyPass *copy_pass = nullptr) = 0;
};

} // namespace MapEditor::Rendering
