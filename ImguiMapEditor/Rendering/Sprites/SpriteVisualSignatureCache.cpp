#include "SpriteVisualSignatureCache.h"
#include <vector>

namespace MapEditor::Rendering {

const SpriteVisualSignature *
SpriteVisualSignatureCache::find(uint32_t sprite_id) const noexcept {
  if (sprite_id == 0) {
    return nullptr;
  }
  return cache_.find(sprite_id);
}

void SpriteVisualSignatureCache::store(uint32_t sprite_id,
                                       const SpriteVisualSignature &sig) {
  if (sprite_id == 0) {
    return;
  }
  if (cache_.size() >= kMaxEntries && cache_.find(sprite_id) == nullptr) {
    cache_.clear();
  }
  cache_[sprite_id] = sig;
}

void SpriteVisualSignatureCache::evictRange(uint32_t min_id,
                                            uint32_t max_id_exclusive) {
  if (min_id >= max_id_exclusive || cache_.empty()) {
    return;
  }
  std::vector<uint32_t> to_erase;
  cache_.forEach([&](uint32_t id, const SpriteVisualSignature &) {
    if (id >= min_id && id < max_id_exclusive) {
      to_erase.push_back(id);
    }
  });
  for (uint32_t id : to_erase) {
    cache_.erase(id);
  }
}

} // namespace MapEditor::Rendering
