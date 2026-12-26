#include "Rendering/Resources/AtlasManager.h"
#include <algorithm>
#include <bit>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Rendering {

bool AtlasManager::ensureInitialized() {
  if (atlas_.isValid()) {
    return true;
  }

  static constexpr int INITIAL_LAYERS = 32;
  if (!atlas_.initialize(INITIAL_LAYERS)) {
    spdlog::error("AtlasManager: Failed to initialize texture array");
    return false;
  }

  spdlog::info(
      "AtlasManager: Texture array initialized ({}x{}, {} initial layers)",
      TextureAtlas::ATLAS_SIZE, TextureAtlas::ATLAS_SIZE, INITIAL_LAYERS);
  return true;
}

void AtlasManager::storeDirect(uint32_t sprite_id, const AtlasRegion *ptr) {
  if (sprite_id >= MAX_DIRECT_LOOKUP_SIZE) {
    return;
  }
  if (sprite_id >= direct_lookup_.size()) {
    const size_t new_size = std::min<size_t>(
        MAX_DIRECT_LOOKUP_SIZE,
        std::bit_ceil(static_cast<size_t>(sprite_id) + 1u));
    direct_lookup_.resize(new_size, nullptr);
  }
  direct_lookup_[sprite_id] = ptr;
}

void AtlasManager::beginBatchUpload() {
  if (ensureInitialized()) {
    atlas_.beginBatchUpload();
  }
}

void AtlasManager::endBatchUpload() { atlas_.endBatchUpload(); }

const AtlasRegion *AtlasManager::addSprite(uint32_t sprite_id,
                                           const uint8_t *rgba_data, int width,
                                           int height) {
  if (const AtlasRegion *existing = getRegion(sprite_id)) {
    return existing;
  }

  if (!rgba_data) {
    spdlog::error("AtlasManager::addSprite called with null data for sprite {}",
                  sprite_id);
    return nullptr;
  }

  if (!ensureInitialized()) {
    return nullptr;
  }

  auto region = atlas_.addSprite(rgba_data, width, height);
  if (!region.has_value()) {
    spdlog::error("Failed to add sprite {} ({}x{}) to texture array",
                  sprite_id, width, height);
    return nullptr;
  }

  region_storage_.push_back(*region);
  AtlasRegion *ptr = &region_storage_.back();
  sprite_regions_[sprite_id] = ptr;
  storeDirect(sprite_id, ptr);
  return ptr;
}

const AtlasRegion *AtlasManager::addSpriteFromPBO(uint32_t sprite_id,
                                                  const uint8_t *pbo_offset,
                                                  int width, int height) {
  if (const AtlasRegion *existing = getRegion(sprite_id)) {
    return existing;
  }

  if (!ensureInitialized()) {
    return nullptr;
  }

  auto region = atlas_.addSpriteFromPBO(pbo_offset, width, height);
  if (!region.has_value()) {
    spdlog::error("Failed to add sprite {} ({}x{}) via PBO", sprite_id, width,
                  height);
    return nullptr;
  }

  region_storage_.push_back(*region);
  AtlasRegion *ptr = &region_storage_.back();
  sprite_regions_[sprite_id] = ptr;
  storeDirect(sprite_id, ptr);
  return ptr;
}

const AtlasRegion *AtlasManager::getWhitePixel() {
  if (white_pixel_) {
    return white_pixel_;
  }
  std::vector<uint8_t> white_data(32 * 32 * 4, 255);
  white_pixel_ = addSprite(WHITE_PIXEL_ID, white_data.data());
  return white_pixel_;
}

const AtlasRegion *AtlasManager::getInvalidItemPlaceholder() {
  if (invalid_placeholder_) {
    return invalid_placeholder_;
  }

  constexpr size_t SIZE = TextureAtlas::SPRITE_SIZE;
  constexpr size_t PIXELS = SIZE * SIZE;
  std::vector<uint8_t> rgba(PIXELS * 4);
  for (size_t i = 0; i < PIXELS; ++i) {
    rgba[i * 4 + 0] = 255;
    rgba[i * 4 + 1] = 64;
    rgba[i * 4 + 2] = 64;
    rgba[i * 4 + 3] = 200;
  }

  invalid_placeholder_ = addSprite(INVALID_PLACEHOLDER_ID, rgba.data());
  return invalid_placeholder_;
}

bool AtlasManager::hasSprite(uint32_t sprite_id) const {
  return getRegion(sprite_id) != nullptr;
}

void AtlasManager::evictSprite(uint32_t sprite_id) {
  if (sprite_id < direct_lookup_.size()) {
    direct_lookup_[sprite_id] = nullptr;
  }
  sprite_regions_.erase(sprite_id);
}

void AtlasManager::bind(uint32_t slot) const { atlas_.bind(slot); }

size_t AtlasManager::getLayerCount() const {
  return static_cast<size_t>(atlas_.getLayerCount());
}

GLuint AtlasManager::getTextureId() const { return atlas_.id(); }

void AtlasManager::forEachSprite(
    std::function<void(uint32_t, const AtlasRegion &)> callback) const {
  if (!callback)
    return;
  sprite_regions_.forEach([&](uint32_t id, AtlasRegion *region) {
    if (region) {
      callback(id, *region);
    }
  });
}

void AtlasManager::clear() {
  atlas_ = TextureAtlas();
  region_storage_.clear();
  sprite_regions_.clear();
  std::fill(direct_lookup_.begin(), direct_lookup_.end(), nullptr);
  white_pixel_ = nullptr;
  invalid_placeholder_ = nullptr;
  spdlog::debug("AtlasManager cleared");
}

} // namespace Rendering
} // namespace MapEditor
