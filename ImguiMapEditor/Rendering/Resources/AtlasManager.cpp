#include "Rendering/Resources/AtlasManager.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include <algorithm>
#include <bit>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor::Rendering {

AtlasManager::~AtlasManager() { shutdown(); }

bool AtlasManager::initialize(GpuDevice &device) {
  if (!device.isValid()) {
    spdlog::error("AtlasManager::initialize: invalid GpuDevice");
    return false;
  }
  if (device_ == &device && atlas_.isValid()) {
    return true;
  }
  if (device_ != nullptr && device_ != &device) {
    shutdown();
  }
  device_ = &device;
  return ensureInitialized();
}

void AtlasManager::shutdown() noexcept {
  clear();
  device_ = nullptr;
}

bool AtlasManager::ensureInitialized() {
  if (atlas_.isValid()) {
    return true;
  }
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }

  if (!atlas_.initialize(*device_, TextureAtlas::INITIAL_LAYERS)) {
    spdlog::error("AtlasManager: Failed to initialize texture array");
    return false;
  }

  spdlog::info(
      "AtlasManager: Texture array initialized ({}x{}, {} initial layers)",
      TextureAtlas::ATLAS_SIZE, TextureAtlas::ATLAS_SIZE,
      TextureAtlas::INITIAL_LAYERS);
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

const AtlasRegion *AtlasManager::storeRegion(uint32_t sprite_id,
                                             const AtlasRegion &region) {
  region_storage_.push_back(region);
  AtlasRegion *ptr = &region_storage_.back();
  sprite_regions_[sprite_id] = ptr;
  storeDirect(sprite_id, ptr);
  return ptr;
}

const AtlasRegion *AtlasManager::addSprite(uint32_t sprite_id,
                                           const uint8_t *rgba_data, int width,
                                           int height,
                                           SDL_GPUCopyPass *copy_pass) {
  if (const AtlasRegion *existing = getRegion(sprite_id)) {
    return existing;
  }

  if (rgba_data == nullptr) {
    spdlog::error("AtlasManager::addSprite called with null data for sprite {}",
                  sprite_id);
    return nullptr;
  }

  if (!ensureInitialized()) {
    return nullptr;
  }

  const auto region = atlas_.addSprite(rgba_data, width, height, copy_pass);
  if (!region.has_value()) {
    spdlog::error("Failed to add sprite {} ({}x{}) to texture array",
                  sprite_id, width, height);
    return nullptr;
  }

  return storeRegion(sprite_id, *region);
}

const AtlasRegion *
AtlasManager::addSpriteFromStager(uint32_t sprite_id,
                                  SpriteUploadStager &stager,
                                  const uint8_t *rgba_data, int width,
                                  int height, SDL_GPUCopyPass *copy_pass) {
  if (const AtlasRegion *existing = getRegion(sprite_id)) {
    return existing;
  }

  if (rgba_data == nullptr) {
    spdlog::error("AtlasManager::addSpriteFromStager called with null data for "
                  "sprite {}",
                  sprite_id);
    return nullptr;
  }

  if (!ensureInitialized()) {
    return nullptr;
  }

  const auto region =
      atlas_.addSpriteFromStager(stager, rgba_data, width, height, copy_pass);
  if (!region.has_value()) {
    spdlog::error("Failed to stage sprite {} ({}x{}) to texture array",
                  sprite_id, width, height);
    return nullptr;
  }

  return storeRegion(sprite_id, *region);
}

const AtlasRegion *AtlasManager::getWhitePixel(SDL_GPUCopyPass *copy_pass) {
  if (white_pixel_ != nullptr) {
    return white_pixel_;
  }
  std::vector<uint8_t> white_data(
      static_cast<size_t>(TextureAtlas::SPRITE_SIZE) *
          TextureAtlas::SPRITE_SIZE * 4u,
      255u);
  white_pixel_ = addSprite(WHITE_PIXEL_ID, white_data.data(),
                           TextureAtlas::SPRITE_SIZE, TextureAtlas::SPRITE_SIZE,
                           copy_pass);
  return white_pixel_;
}

const AtlasRegion *
AtlasManager::getInvalidItemPlaceholder(SDL_GPUCopyPass *copy_pass) {
  if (invalid_placeholder_ != nullptr) {
    return invalid_placeholder_;
  }

  constexpr size_t kSize = TextureAtlas::SPRITE_SIZE;
  constexpr size_t kPixels = kSize * kSize;
  std::vector<uint8_t> rgba(kPixels * 4u);
  for (size_t i = 0; i < kPixels; ++i) {
    rgba[i * 4u + 0u] = 255u;
    rgba[i * 4u + 1u] = 64u;
    rgba[i * 4u + 2u] = 64u;
    rgba[i * 4u + 3u] = 200u;
  }

  invalid_placeholder_ =
      addSprite(INVALID_PLACEHOLDER_ID, rgba.data(),
                static_cast<int>(kSize), static_cast<int>(kSize), copy_pass);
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

std::vector<uint32_t>
AtlasManager::evictSpritesInRange(uint32_t min_id, uint32_t max_id_exclusive) {
  std::vector<uint32_t> evicted;
  if (min_id >= max_id_exclusive) {
    return evicted;
  }
  sprite_regions_.forEach([&](uint32_t id, AtlasRegion * /*region*/) {
    if (id >= min_id && id < max_id_exclusive && id != WHITE_PIXEL_ID &&
        id != INVALID_PLACEHOLDER_ID) {
      evicted.push_back(id);
    }
  });
  for (uint32_t id : evicted) {
    evictSprite(id);
  }
  return evicted;
}

size_t AtlasManager::getLayerCount() const {
  return static_cast<size_t>(atlas_.getLayerCount());
}

void AtlasManager::forEachSprite(
    std::function<void(uint32_t, const AtlasRegion &)> callback) const {
  if (!callback) {
    return;
  }
  sprite_regions_.forEach([&](uint32_t id, AtlasRegion *region) {
    if (region != nullptr) {
      callback(id, *region);
    }
  });
}

void AtlasManager::clear() {
  atlas_.shutdown();
  region_storage_.clear();
  sprite_regions_.clear();
  std::fill(direct_lookup_.begin(), direct_lookup_.end(), nullptr);
  white_pixel_ = nullptr;
  invalid_placeholder_ = nullptr;
  spdlog::debug("AtlasManager cleared");
}

} // namespace MapEditor::Rendering
