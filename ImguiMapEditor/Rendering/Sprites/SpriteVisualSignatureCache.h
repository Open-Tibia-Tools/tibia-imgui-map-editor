#pragma once

#include "Core/FlatHashMap.h"
#include "Services/Visual/SpriteVisualSignature.h"

#include <cstddef>
#include <cstdint>

namespace MapEditor::Rendering {

using SpriteVisualSignature = Services::Visual::SpriteVisualSignature;

/**
 * Lazy CPU cache for SpriteVisualSignature entries keyed by sprite ID.
 * Caches invalid/empty results as well so missing sprites are never re-read.
 * All reads and writes occur on the main thread.
 */
class SpriteVisualSignatureCache {
public:
  static constexpr size_t kMaxEntries = 32768u;

  SpriteVisualSignatureCache() = default;
  ~SpriteVisualSignatureCache() = default;

  SpriteVisualSignatureCache(const SpriteVisualSignatureCache &) = delete;
  SpriteVisualSignatureCache &
  operator=(const SpriteVisualSignatureCache &) = delete;
  SpriteVisualSignatureCache(SpriteVisualSignatureCache &&) noexcept = default;
  SpriteVisualSignatureCache &
  operator=(SpriteVisualSignatureCache &&) noexcept = default;

  [[nodiscard]] const SpriteVisualSignature *
  find(uint32_t sprite_id) const noexcept;

  void store(uint32_t sprite_id, const SpriteVisualSignature &sig);

  void clear() noexcept { cache_.clear(); }
  void evictRange(uint32_t min_id, uint32_t max_id_exclusive);

  [[nodiscard]] size_t size() const noexcept { return cache_.size(); }

private:
  Core::FlatHashMap<uint32_t, SpriteVisualSignature> cache_;
};

} // namespace MapEditor::Rendering
