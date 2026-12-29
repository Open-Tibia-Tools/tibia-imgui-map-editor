#pragma once
#include "IO/ISpriteSource.h"
#include "IO/SprReader.h"
#include "Rendering/Core/Texture.h"
#include <list>
#include <memory>
#include <unordered_map>


namespace MapEditor {
namespace Rendering {

class GpuDevice;

/**
 * Simple texture cache for overlay/ImGui rendering.
 *
 * Provides individual textures for use with ImGui AddImage and similar APIs
 * that require 2D texture IDs. This is separate from the atlas-based
 * batched rendering system used for map tiles.
 *
 * Usage: PreviewRenderer, UI widgets that need sprite textures
 */
class OverlaySpriteCache {
public:
  explicit OverlaySpriteCache(std::shared_ptr<IO::ISpriteSource> sprite_source,
                              GpuDevice *device = nullptr)
      : sprite_source_(std::move(sprite_source)), device_(device) {}

  explicit OverlaySpriteCache(std::shared_ptr<IO::SprReader> spr_reader,
                              GpuDevice *device = nullptr)
      : OverlaySpriteCache(
            std::static_pointer_cast<IO::ISpriteSource>(std::move(spr_reader)),
            device) {}

  ~OverlaySpriteCache() = default;

  // Non-copyable
  OverlaySpriteCache(const OverlaySpriteCache &) = delete;
  OverlaySpriteCache &operator=(const OverlaySpriteCache &) = delete;

  void setGpuDevice(GpuDevice *device);
  [[nodiscard]] GpuDevice *getGpuDevice() const noexcept { return device_; }

  /**
   * Get texture for a sprite ID, or placeholder if not found.
   * Never returns nullptr.
   */
  Texture &getTextureOrPlaceholder(uint32_t sprite_id);

  /**
   * Get texture for a sprite ID, or nullptr if unavailable/failed to decode.
   */
  Texture *tryGetTexture(uint32_t sprite_id);

  /**
   * Clear all cached textures.
   */
  void clearCache() {
    cache_.clear();
    lru_order_.clear();
    lru_map_.clear();
  }

  /**
   * Get cache size.
   */
  size_t getCacheSize() const { return cache_.size(); }

private:
  static constexpr size_t MAX_CACHE_SIZE = 2048u;
  void createPlaceholder();
  Texture *loadSprite(uint32_t sprite_id);

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  GpuDevice *device_ = nullptr;
  std::unordered_map<uint32_t, std::unique_ptr<Texture>> cache_;
  std::list<uint32_t> lru_order_;
  std::unordered_map<uint32_t, std::list<uint32_t>::iterator> lru_map_;
  std::unique_ptr<Texture> placeholder_;
};

} // namespace Rendering
} // namespace MapEditor
