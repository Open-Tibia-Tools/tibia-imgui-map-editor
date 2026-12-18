#pragma once

#include "Core/Config.h"
#include "Rendering/Resources/AtlasShelfAllocator.h"
#include <cstdint>
#include <glad/glad.h>
#include <optional>


namespace MapEditor {
namespace Rendering {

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
  float u_min = 0.0f;       // UV left
  float v_min = 0.0f;       // UV top
  float u_max = 1.0f;       // UV right
  float v_max = 1.0f;       // UV bottom
};

/**
 * RAII wrapper for a GL_TEXTURE_2D_ARRAY.
 * Manages multiple 4096x4096 layers in a single texture array using
 * AtlasShelfAllocator (Uniform1x1 for 32x32 and MultiCellShelf for >32x32 up
 * to 384x384).
 *
 * This enables single-draw-call rendering by sampling layer via atlas_layer.
 */
class TextureAtlas {
public:
  static constexpr int ATLAS_SIZE = Config::Rendering::ATLAS_SIZE;
  static constexpr int SPRITE_SIZE = Config::Rendering::SPRITE_SIZE;
  static constexpr int SPRITES_PER_ROW = Config::Rendering::SPRITES_PER_ROW;
  static constexpr int SPRITES_PER_LAYER = Config::Rendering::SPRITES_PER_LAYER;
  static constexpr int MAX_LAYERS = Config::Rendering::MAX_ATLAS_LAYERS;

  TextureAtlas();
  ~TextureAtlas();

  // Non-copyable (GPU resource)
  TextureAtlas(const TextureAtlas &) = delete;
  TextureAtlas &operator=(const TextureAtlas &) = delete;

  // Moveable
  TextureAtlas(TextureAtlas &&other) noexcept;
  TextureAtlas &operator=(TextureAtlas &&other) noexcept;

  /**
   * Initialize the texture array on the GPU.
   * Must be called before addSprite().
   * @param initial_layers Number of layers to pre-allocate (default: 1)
   * @return true if successful
   */
  bool initialize(int initial_layers = 1);

  /**
   * Add a variable-size sprite to the atlas array.
   * Automatically activates/expands layers as needed.
   * @param rgba_data Pointer to pixel_width*pixel_height*4 bytes of RGBA data
   * @param pixel_width Sprite width in pixels (32..384, multiple of 32)
   * @param pixel_height Sprite height in pixels (32..384, multiple of 32)
   * @return AtlasRegion with layer and UV coordinates, or nullopt on failure
   */
  std::optional<AtlasRegion> addSprite(const uint8_t *rgba_data,
                                       int pixel_width = SPRITE_SIZE,
                                       int pixel_height = SPRITE_SIZE);

  /**
   * Add a variable-size sprite from a bound PBO (Pixel Buffer Object).
   * GL_PIXEL_UNPACK_BUFFER must be bound before calling.
   * @param pbo_offset Offset into the PBO (cast as pointer)
   * @param pixel_width Sprite width in pixels (32..384, multiple of 32)
   * @param pixel_height Sprite height in pixels (32..384, multiple of 32)
   * @return AtlasRegion with layer and UV coordinates, or nullopt on failure
   */
  std::optional<AtlasRegion> addSpriteFromPBO(const uint8_t *pbo_offset,
                                              int pixel_width = SPRITE_SIZE,
                                              int pixel_height = SPRITE_SIZE);

  /**
   * Bind/unbind texture array once around a batch of addSpriteFromPBO calls to
   * eliminate redundant glBindTexture/glBindTexture(0) driver calls.
   */
  void beginBatchUpload();
  void endBatchUpload();

  /**
   * Free a previously allocated sprite slot in the shelf allocator.
   */
  void freeSlot(const AtlasRegion &region);

  /**
   * Bind the texture array to a texture slot.
   * @param slot Texture unit (0-15)
   */
  void bind(uint32_t slot = 0) const;

  /**
   * Unbind texture from current slot.
   */
  void unbind() const;

  /**
   * Get number of active layers in use by the shelf allocator.
   */
  int getLayerCount() const { return shelf_allocator_.layerCount(); }

  /**
   * Get number of GPU layers currently allocated in storage.
   */
  int getAllocatedLayerCount() const { return allocated_layers_; }

  /**
   * Get total number of sprites across all layers.
   */
  int getTotalSpriteCount() const { return shelf_allocator_.activeSprites(); }

  /**
   * Get OpenGL texture ID.
   */
  GLuint id() const { return texture_id_; }

  /**
   * Check if atlas is valid (initialized).
   */
  bool isValid() const { return texture_id_ != 0; }

  /**
   * Get version number. Incremented when texture object changes (e.g., during
   * expansion). Used by SpriteBatch to detect stale texture bindings.
   */
  uint64_t getVersion() const { return version_; }

private:
  int addLayer(AtlasShelfAllocator::LayerRole role);
  std::optional<AtlasRegion> allocateAndUploadRegion(int pixel_width,
                                                     int pixel_height,
                                                     const uint8_t *data_ptr);
  void release();

  GLuint texture_id_ = 0;
  int allocated_layers_ = 0; // Number of layers in GPU memory
  int max_layers_ = MAX_LAYERS;
  uint64_t version_ = 0; // Incremented on texture object change
  bool batch_upload_bound_ = false;
  AtlasShelfAllocator shelf_allocator_;
};

} // namespace Rendering
} // namespace MapEditor
