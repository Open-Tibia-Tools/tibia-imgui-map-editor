#pragma once

#include "Core/FlatHashMap.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace MapEditor::Rendering {

/**
 * Orientation-, shape-, and contour-independent color-palette descriptor built
 * from opaque pixels (soft-binned OKLab color histogram). Pure CPU,
 * headless-testable, zero GL/ImGui dependencies.
 */
struct SpriteVisualSignature {
  static constexpr size_t kLBins = 6;
  static constexpr size_t kABins = 7;
  static constexpr size_t kBBins = 7;
  static constexpr size_t kColorBins = kLBins * kABins * kBBins;

  std::array<float, kColorBins> color_hist{};
  bool valid = false;

  void accumulate(const SpriteVisualSignature &other) noexcept;
  bool finalizeAccumulated() noexcept;

  [[nodiscard]] static SpriteVisualSignature
  computeFromRgba(uint16_t width, uint16_t height,
                  std::span<const uint8_t> rgba);

  [[nodiscard]] static SpriteVisualSignature
  pool(std::span<const SpriteVisualSignature *const> signatures);

  [[nodiscard]] static float
  computeSimilarity(const SpriteVisualSignature &a,
                    const SpriteVisualSignature &b) noexcept;
};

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

  [[nodiscard]] size_t size() const noexcept { return cache_.size(); }

private:
  Core::FlatHashMap<uint32_t, SpriteVisualSignature> cache_;
};

} // namespace MapEditor::Rendering
