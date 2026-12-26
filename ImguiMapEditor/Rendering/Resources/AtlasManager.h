#pragma once
#include "Core/FlatHashMap.h"
#include "Rendering/Resources/TextureAtlas.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace MapEditor {
namespace Rendering {

/**
 * Manages a single texture array atlas and provides O(1) sprite -> region
 * lookup using a dynamically grown flat lookup table (covering all Tibia 15+
 * sprite IDs without hashing) plus a flat hash map for sparse/sentinel IDs.
 */
class AtlasManager {
public:
  // Covers primary + colorized outfit IDs in O(1) direct flat array lookup
  static constexpr uint32_t INITIAL_DIRECT_LOOKUP_SIZE = 524288u;
  static constexpr uint32_t MAX_DIRECT_LOOKUP_SIZE = 2097152u;

  AtlasManager() = default;
  ~AtlasManager() = default;

  AtlasManager(const AtlasManager &) = delete;
  AtlasManager &operator=(const AtlasManager &) = delete;

  AtlasManager(AtlasManager &&) = default;
  AtlasManager &operator=(AtlasManager &&) = default;

  const AtlasRegion *addSprite(uint32_t sprite_id, const uint8_t *rgba_data,
                               int width = TextureAtlas::SPRITE_SIZE,
                               int height = TextureAtlas::SPRITE_SIZE);

  inline const AtlasRegion *getRegion(uint32_t sprite_id) const noexcept {
    if (sprite_id < direct_lookup_.size()) {
      return direct_lookup_[sprite_id];
    }
    if (auto *ptr = sprite_regions_.find(sprite_id)) {
      return *ptr;
    }
    return nullptr;
  }

  bool hasSprite(uint32_t sprite_id) const;
  void evictSprite(uint32_t sprite_id);

  void bind(uint32_t slot = 0) const;

  size_t getLayerCount() const;
  size_t getAllocatedLayerCount() const {
    return static_cast<size_t>(atlas_.getAllocatedLayerCount());
  }

  const AtlasRegion *getWhitePixel();

  static constexpr uint32_t WHITE_PIXEL_ID = 0xFFFFFFFF;
  static constexpr uint32_t INVALID_PLACEHOLDER_ID = 0xFFFFFFFE;

  const AtlasRegion *getInvalidItemPlaceholder();

  size_t getTotalSpriteCount() const { return region_storage_.size(); }

  void clear();

  void forEachSprite(
      std::function<void(uint32_t, const AtlasRegion &)> callback) const;

  void beginBatchUpload();
  void endBatchUpload();

  const AtlasRegion *addSpriteFromPBO(uint32_t sprite_id,
                                      const uint8_t *pbo_offset,
                                      int width = TextureAtlas::SPRITE_SIZE,
                                      int height = TextureAtlas::SPRITE_SIZE);

  GLuint getTextureId() const;
  uint64_t getAtlasVersion() const { return atlas_.getVersion(); }

private:
  bool ensureInitialized();
  void storeDirect(uint32_t sprite_id, const AtlasRegion *ptr);

  TextureAtlas atlas_;
  std::deque<AtlasRegion> region_storage_;
  Core::FlatHashMap<uint32_t, AtlasRegion *> sprite_regions_;
  std::vector<const AtlasRegion *> direct_lookup_{INITIAL_DIRECT_LOOKUP_SIZE,
                                                  nullptr};
  const AtlasRegion *white_pixel_ = nullptr;
  const AtlasRegion *invalid_placeholder_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
