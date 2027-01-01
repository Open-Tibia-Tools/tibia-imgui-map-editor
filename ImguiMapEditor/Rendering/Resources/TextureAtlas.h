#pragma once

#include "Core/Config.h"
#include "Core/TextureHandle.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuTexture.h"
#include "Rendering/Resources/AtlasShelfAllocator.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Rendering {

class SpriteUploadStager;

/**
 * Represents a region within a texture atlas array where a sprite is stored.
 * Contains UV coordinates, pixel bounds, and layer for rendering.
 */
struct AtlasRegion {
  static constexpr uint32_t INVALID_SENTINEL = 0xFFFFFFFFu;

  uint32_t atlas_index = 0; // Which layer in the texture array
  int32_t pixel_x = 0;
  int32_t pixel_y = 0;
  int32_t pixel_width = 32;
  int32_t pixel_height = 32;
  int32_t slot_width = 1;
  int32_t slot_height = 1;
  float u_min = 0.0f; // UV left
  float v_min = 0.0f; // UV top
  float u_max = 1.0f; // UV right
  float v_max = 1.0f; // UV bottom
};

/**
 * RAII wrapper for a 2D array texture atlas backed by SDL_GPU.
 * Starts at INITIAL_LAYERS (2 layers = 128 MiB) and expands lazily
 * (2 -> 4 -> 8 -> ... up to MAX_LAYERS) using GPU texture-to-texture copies.
 */
class TextureAtlas {
public:
  static constexpr int ATLAS_SIZE = Config::Rendering::ATLAS_SIZE;
  static constexpr int SPRITE_SIZE = Config::Rendering::SPRITE_SIZE;
  static constexpr int SPRITES_PER_ROW = Config::Rendering::SPRITES_PER_ROW;
  static constexpr int SPRITES_PER_LAYER = Config::Rendering::SPRITES_PER_LAYER;
  static constexpr int MAX_LAYERS = Config::Rendering::MAX_ATLAS_LAYERS;
  static constexpr int INITIAL_LAYERS = 2;
  static constexpr uint32_t MIP_LEVELS = 6u;

  static_assert(SPRITE_SIZE % (1 << (MIP_LEVELS - 1u)) == 0,
                "TextureAtlas mip chain must divide base sprite slot evenly");
  static_assert((ATLAS_SIZE >> (MIP_LEVELS - 1u)) >= 1,
                "TextureAtlas mip chain exceeds atlas dimensions");

  TextureAtlas() = default;
  ~TextureAtlas();

  TextureAtlas(const TextureAtlas &) = delete;
  TextureAtlas &operator=(const TextureAtlas &) = delete;

  TextureAtlas(TextureAtlas &&other) noexcept;
  TextureAtlas &operator=(TextureAtlas &&other) noexcept;

  /**
   * Initialize the 2D array texture on the GPU.
   * @param device Valid GpuDevice (non-owning)
   * @param initial_layers Number of layers to pre-allocate (default: 2)
   * @return true if successful
   */
  [[nodiscard]] bool initialize(GpuDevice &device,
                                int initial_layers = INITIAL_LAYERS);

  /**
   * Release GPU texture and reset allocator state.
   */
  void shutdown() noexcept;

  /**
   * Add a variable-size sprite to the atlas array and upload immediately
   * (into copy_pass if provided, or via standalone command buffer).
   */
  std::optional<AtlasRegion> addSprite(const uint8_t *rgba_data,
                                       int pixel_width = SPRITE_SIZE,
                                       int pixel_height = SPRITE_SIZE,
                                       SDL_GPUCopyPass *copy_pass = nullptr);

  /**
   * Allocate an atlas slot and stage pixel upload via SpriteUploadStager.
   * Flushes stager safely prior to texture array expansion if needed.
   */
  std::optional<AtlasRegion>
  addSpriteFromStager(SpriteUploadStager &stager, const uint8_t *rgba_data,
                      int pixel_width = SPRITE_SIZE,
                      int pixel_height = SPRITE_SIZE,
                      SDL_GPUCopyPass *copy_pass = nullptr);

  [[nodiscard]] int getLayerCount() const noexcept {
    return shelf_allocator_.layerCount();
  }

  [[nodiscard]] int getAllocatedLayerCount() const noexcept {
    return allocated_layers_;
  }

  [[nodiscard]] int getTotalSpriteCount() const noexcept {
    return shelf_allocator_.activeSprites();
  }

  [[nodiscard]] SDL_GPUTexture *handle() const noexcept {
    return texture_.handle();
  }

  [[nodiscard]] Core::TextureHandle textureHandle() const noexcept {
    return Core::TextureHandle::fromPtr(texture_.handle());
  }

  [[nodiscard]] bool isValid() const noexcept {
    return device_ != nullptr && device_->isValid() && texture_.isValid();
  }

  [[nodiscard]] uint64_t getVersion() const noexcept { return version_; }

private:
  struct MipLevelView {
    const uint8_t *data = nullptr;
    int width = 0;
    int height = 0;
  };

  [[nodiscard]] std::array<MipLevelView, MIP_LEVELS>
  generateMipChain(const uint8_t *mip0_rgba, int pixel_width, int pixel_height);
  [[nodiscard]] std::optional<AtlasShelfAllocator::Placement>
  allocateSlot(int pixel_width, int pixel_height, SDL_GPUCopyPass *copy_pass,
               SpriteUploadStager *stager);
  int addLayer(AtlasShelfAllocator::LayerRole role,
               SDL_GPUCopyPass *copy_pass);
  [[nodiscard]] bool expandTextureStorage(int new_allocated,
                                          SDL_GPUCopyPass *copy_pass);
  [[nodiscard]] bool uploadRegion(int pixel_x, int pixel_y, int layer,
                                  int pixel_width, int pixel_height,
                                  const uint8_t *rgba_data,
                                  SDL_GPUCopyPass *copy_pass);
  [[nodiscard]] static AtlasRegion
  makeAtlasRegion(const AtlasShelfAllocator::Placement &placement,
                  int pixel_width, int pixel_height) noexcept;

  GpuDevice *device_ = nullptr;
  GpuTexture texture_;
  int allocated_layers_ = 0;
  int max_layers_ = MAX_LAYERS;
  uint64_t version_ = 0;
  AtlasShelfAllocator shelf_allocator_;
  std::vector<uint8_t> mip_scratch_;
};

} // namespace MapEditor::Rendering
