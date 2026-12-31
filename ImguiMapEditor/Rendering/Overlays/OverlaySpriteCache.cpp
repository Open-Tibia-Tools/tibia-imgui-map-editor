#include "Rendering/Overlays/OverlaySpriteCache.h"

#include "Rendering/Core/GpuDevice.h"
#include <vector>

namespace MapEditor::Rendering {

void OverlaySpriteCache::clearCache() {
  if (device_ != nullptr && device_->isValid()) {
    for (auto &[id, tex] : cache_) {
      if (tex) {
        device_->deferReleaseTexture(tex->releaseGpuHandle());
      }
    }
  }
  cache_.clear();
  lru_order_.clear();
  lru_map_.clear();
}

void OverlaySpriteCache::setGpuDevice(GpuDevice *device) {
  if (device_ != device) {
    clearCache();
    if (placeholder_ && device_ != nullptr && device_->isValid()) {
      device_->deferReleaseTexture(placeholder_->releaseGpuHandle());
    }
    placeholder_.reset();
    device_ = device;
  }
}

void OverlaySpriteCache::createPlaceholder() {
  if (device_ == nullptr || !device_->isValid()) {
    placeholder_ = std::make_unique<Texture>();
    return;
  }

  // Create a 32x32 magenta/black checkerboard placeholder texture
  std::vector<uint8_t> data(32u * 32u * 4u);

  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const int idx = (y * 32 + x) * 4;
      const bool checker = ((x / 8) + (y / 8)) % 2 == 0;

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

  auto tex = std::make_unique<Texture>();
  if (tex->create(*device_, 32u, 32u, data.data())) {
    placeholder_ = std::move(tex);
  } else {
    placeholder_ = std::make_unique<Texture>();
  }
}

Texture *OverlaySpriteCache::loadSprite(uint32_t sprite_id) {
  if (device_ == nullptr || !device_->isValid() || !sprite_source_ ||
      sprite_id == 0u) {
    return nullptr;
  }

  auto sprite = sprite_source_->loadDecodedSprite(sprite_id);
  if (!sprite || !sprite->valid()) {
    return nullptr;
  }

  auto texture = std::make_unique<Texture>();
  if (!texture->create(*device_, sprite->width, sprite->height,
                       sprite->rgba_data.data())) {
    return nullptr;
  }

  Texture *ptr = texture.get();
  lru_order_.push_front(sprite_id);
  lru_map_[sprite_id] = lru_order_.begin();
  cache_[sprite_id] = std::move(texture);
  while (cache_.size() > MAX_CACHE_SIZE && !lru_order_.empty()) {
    const uint32_t oldest = lru_order_.back();
    lru_order_.pop_back();
    lru_map_.erase(oldest);
    if (auto evict_it = cache_.find(oldest); evict_it != cache_.end()) {
      if (evict_it->second) {
        device_->deferReleaseTexture(evict_it->second->releaseGpuHandle());
      }
      cache_.erase(evict_it);
    }
  }

  return ptr;
}

Texture *OverlaySpriteCache::tryGetTexture(uint32_t sprite_id) {
  if (device_ == nullptr || !device_->isValid() || sprite_id == 0u) {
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

} // namespace MapEditor::Rendering
