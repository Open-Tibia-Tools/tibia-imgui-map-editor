#include "SpriteVisualSignatureCache.h"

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

} // namespace MapEditor::Rendering
