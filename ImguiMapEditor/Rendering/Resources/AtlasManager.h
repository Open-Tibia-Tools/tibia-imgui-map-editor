#pragma once

#include "Core/FlatHashMap.h"
#include "Core/TextureHandle.h"
#include "Rendering/Resources/TextureAtlas.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;
class SpriteUploadStager;

/**
 * Manages a single texture array atlas and provides O(1) sprite -> region
 * lookup using a dynamically grown flat lookup table (covering all Tibia 15+
 * sprite IDs without hashing) plus a flat hash map for sparse/sentinel IDs.
 */
class AtlasManager {
public:
  static constexpr uint32_t INITIAL_DIRECT_LOOKUP_SIZE = 524288u;
  static constexpr uint32_t MAX_DIRECT_LOOKUP_SIZE = 2097152u;
  static constexpr uint32_t WHITE_PIXEL_ID = 0xFFFFFFFFu;
  static constexpr uint32_t INVALID_PLACEHOLDER_ID = 0xFFFFFFFEu;

  AtlasManager() = default;
  ~AtlasManager();

  AtlasManager(const AtlasManager &) = delete;
  AtlasManager &operator=(const AtlasManager &) = delete;

  AtlasManager(AtlasManager &&) = default;
  AtlasManager &operator=(AtlasManager &&) = default;

  [[nodiscard]] bool initialize(GpuDevice &device);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr && atlas_.isValid();
  }

  const AtlasRegion *addSprite(uint32_t sprite_id, const uint8_t *rgba_data,
                               int width = TextureAtlas::SPRITE_SIZE,
                               int height = TextureAtlas::SPRITE_SIZE,
                               SDL_GPUCopyPass *copy_pass = nullptr);

  const AtlasRegion *
  addSpriteFromStager(uint32_t sprite_id, SpriteUploadStager &stager,
                      const uint8_t *rgba_data,
                      int width = TextureAtlas::SPRITE_SIZE,
                      int height = TextureAtlas::SPRITE_SIZE,
                      SDL_GPUCopyPass *copy_pass = nullptr);

  [[nodiscard]] inline const AtlasRegion *
  getRegion(uint32_t sprite_id) const noexcept {
    if (sprite_id < direct_lookup_.size()) {
      return direct_lookup_[sprite_id];
    }
    if (const auto *ptr = sprite_regions_.find(sprite_id)) {
      return *ptr;
    }
    return nullptr;
  }

  [[nodiscard]] bool hasSprite(uint32_t sprite_id) const;
  void evictSprite(uint32_t sprite_id);
  [[nodiscard]] std::vector<uint32_t>
  evictSpritesInRange(uint32_t min_id, uint32_t max_id_exclusive);

  [[nodiscard]] size_t getLayerCount() const;
  [[nodiscard]] size_t getAllocatedLayerCount() const {
    return static_cast<size_t>(atlas_.getAllocatedLayerCount());
  }

  const AtlasRegion *getWhitePixel(SDL_GPUCopyPass *copy_pass = nullptr);
  const AtlasRegion *
  getInvalidItemPlaceholder(SDL_GPUCopyPass *copy_pass = nullptr);

  [[nodiscard]] size_t getTotalSpriteCount() const {
    return region_storage_.size();
  }

  void clear();

  void forEachSprite(
      std::function<void(uint32_t, const AtlasRegion &)> callback) const;

  [[nodiscard]] SDL_GPUTexture *getTexture() const noexcept {
    return atlas_.handle();
  }
  [[nodiscard]] Core::TextureHandle getTextureHandle() const noexcept {
    return atlas_.textureHandle();
  }
  [[nodiscard]] uint64_t getAtlasVersion() const noexcept {
    return atlas_.getVersion();
  }

private:
  bool ensureInitialized();
  const AtlasRegion *storeRegion(uint32_t sprite_id, const AtlasRegion &region);
  void storeDirect(uint32_t sprite_id, const AtlasRegion *ptr);

  GpuDevice *device_ = nullptr;
  TextureAtlas atlas_;
  std::deque<AtlasRegion> region_storage_;
  Core::FlatHashMap<uint32_t, AtlasRegion *> sprite_regions_;
  std::vector<const AtlasRegion *> direct_lookup_{INITIAL_DIRECT_LOOKUP_SIZE,
                                                  nullptr};
  const AtlasRegion *white_pixel_ = nullptr;
  const AtlasRegion *invalid_placeholder_ = nullptr;
};

} // namespace MapEditor::Rendering
