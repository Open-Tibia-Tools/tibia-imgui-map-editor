#include "OverlaySpriteCache.h"

namespace MapEditor {
namespace Rendering {

void OverlaySpriteCache::createPlaceholder() {
  // Create a 32x32 magenta/black checkerboard placeholder texture
  std::vector<uint8_t> data(32 * 32 * 4);

  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      int idx = (y * 32 + x) * 4;
      bool checker = ((x / 8) + (y / 8)) % 2 == 0;

      if (checker) {
        data[idx + 0] = 255;
        data[idx + 1] = 0;
        data[idx + 2] = 255;
        data[idx + 3] = 255;
      } else {
        data[idx + 0] = 0;
        data[idx + 1] = 0;
        data[idx + 2] = 0;
        data[idx + 3] = 255;
      }
    }
  }

  placeholder_ = std::make_unique<Texture>(32, 32, data.data());
}

Texture *OverlaySpriteCache::loadSprite(uint32_t sprite_id) {
  if (!sprite_source_ || sprite_id == 0) {
    return nullptr;
  }

  auto sprite = sprite_source_->loadDecodedSprite(sprite_id);
  if (!sprite || !sprite->valid()) {
    return nullptr;
  }

  auto texture = std::make_unique<Texture>(sprite->width, sprite->height,
                                           sprite->rgba_data.data());
  Texture *ptr = texture.get();
  lru_order_.push_front(sprite_id);
  lru_map_[sprite_id] = lru_order_.begin();
  cache_[sprite_id] = std::move(texture);
  while (cache_.size() > MAX_CACHE_SIZE && !lru_order_.empty()) {
    const uint32_t oldest = lru_order_.back();
    lru_order_.pop_back();
    lru_map_.erase(oldest);
    cache_.erase(oldest);
  }

  return ptr;
}

Texture *OverlaySpriteCache::tryGetTexture(uint32_t sprite_id) {
  if (sprite_id == 0) {
    return nullptr;
  }
  auto it = cache_.find(sprite_id);
  if (it != cache_.end()) {
    if (auto lru_it = lru_map_.find(sprite_id); lru_it != lru_map_.end()) {
      lru_order_.splice(lru_order_.begin(), lru_order_, lru_it->second);
    }
    return it->second.get();
  }
  return loadSprite(sprite_id);
}

Texture &OverlaySpriteCache::getTextureOrPlaceholder(uint32_t sprite_id) {
  if (Texture *tex = tryGetTexture(sprite_id)) {
    return *tex;
  }
  if (!placeholder_) {
    createPlaceholder();
  }
  return *placeholder_;
}

} // namespace Rendering
} // namespace MapEditor
