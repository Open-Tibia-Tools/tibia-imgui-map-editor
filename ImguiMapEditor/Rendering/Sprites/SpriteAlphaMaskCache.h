#pragma once

#include "Core/FlatHashMap.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Rendering {

/**
 * Pure CPU, headless-testable 1-bit-per-pixel sprite alpha mask cache.
 *
 * Uses an adaptive alpha threshold:
 * - Default: alpha > kAlphaThreshold (32, matching REDUX-WX pixel selection
 *   so shadow / anti-aliased fringes do not steal clicks).
 * - Fallback: alpha > kTranslucentAlphaThreshold (2, matching shader discard
 *   a < 0.01) ONLY for sprites whose maximum alpha is <= 32, keeping
 *   ultra-translucent glass/water sprites selectable.
 * - Completely transparent sprites (max_alpha <= 2) consume zero bit-slab words.
 *
 * All reads and writes occur on the main thread (zero locking, zero GL calls).
 */
class SpriteAlphaMaskCache {
public:
  static constexpr uint8_t kAlphaThreshold = 32;
  static constexpr uint8_t kTranslucentAlphaThreshold = 2;
  static constexpr uint32_t kDirectLookupLimit = 524288u; // 512K direct entries (covers Tibia 15.25+)

  /**
   * Direct zero-lookup view over a cached 1-bit sprite alpha mask.
   * Valid only until the next mutating call (storeFromRgba/clear).
   */
  struct MaskView {
    const uint64_t *words = nullptr;
    uint16_t width = 0;
    uint16_t height = 0;
    bool empty = true;
    bool all_opaque = false;

    [[nodiscard]] bool isValid() const noexcept {
      return width > 0 && height > 0;
    }

    [[nodiscard]] inline bool isOpaque(int px, int py) const noexcept {
      if (empty || px < 0 || py < 0 || px >= static_cast<int>(width) ||
          py >= static_cast<int>(height)) {
        return false;
      }
      if (all_opaque) {
        return true;
      }
      const size_t bit_idx = static_cast<size_t>(py) *
                                 static_cast<size_t>(width) +
                             static_cast<size_t>(px);
      return (words[bit_idx >> 6] & (uint64_t{1} << (bit_idx & 63u))) != 0;
    }

    [[nodiscard]] bool isOpaqueInRadius(int px, int py,
                                        int chebyshevRadius) const noexcept;
  };

  SpriteAlphaMaskCache() = default;
  ~SpriteAlphaMaskCache() = default;

  SpriteAlphaMaskCache(const SpriteAlphaMaskCache &) = delete;
  SpriteAlphaMaskCache &operator=(const SpriteAlphaMaskCache &) = delete;
  SpriteAlphaMaskCache(SpriteAlphaMaskCache &&) noexcept = default;
  SpriteAlphaMaskCache &operator=(SpriteAlphaMaskCache &&) noexcept = default;

  /**
   * Pack an RGBA8 top-down sprite buffer into the 1-bit alpha mask cache.
   * No-op if spriteId == 0, dimensions are zero, or rgba is too small.
   */
  void storeFromRgba(uint32_t spriteId, uint16_t width, uint16_t height,
                     std::span<const uint8_t> rgba);

  /**
   * Returns true if a mask entry (including an empty-sprite entry) is cached.
   */
  [[nodiscard]] bool hasMask(uint32_t spriteId) const noexcept;

  /**
   * Returns a zero-lookup MaskView for spriteId (invalid view if uncached).
   */
  [[nodiscard]] MaskView getMaskView(uint32_t spriteId) const noexcept;

  /**
   * O(1), zero-allocation pixel opacity query.
   * Returns false for uncached sprites, empty sprites, or out-of-bounds coords.
   */
  [[nodiscard]] bool isPixelOpaque(uint32_t spriteId, int px,
                                   int py) const noexcept;

  /**
   * Returns true if any pixel within the Chebyshev neighborhood
   * [px - r, px + r] x [py - r, py + r] is opaque (e.g. r=4 for fluid items).
   */
  [[nodiscard]] bool isPixelOpaqueInRadius(uint32_t spriteId, int px, int py,
                                           int chebyshevRadius) const noexcept;

  /**
   * Returns cached {width, height} for spriteId, or {0, 0} if not cached.
   */
  [[nodiscard]] std::pair<uint16_t, uint16_t>
  getDimensions(uint32_t spriteId) const noexcept;

  void clear() noexcept;

  [[nodiscard]] size_t size() const noexcept { return entry_count_; }

  [[nodiscard]] size_t slabWordCount() const noexcept {
    return bit_slab_.size();
  }

private:
  static constexpr uint8_t kFlagPresent = 1u << 0;
  static constexpr uint8_t kFlagEmpty = 1u << 1;
  static constexpr uint8_t kFlagAllOpaque = 1u << 2;

  struct MaskEntry {
    uint32_t slab_offset = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint8_t flags = 0;

    [[nodiscard]] bool isPresent() const noexcept {
      return (flags & kFlagPresent) != 0;
    }
    [[nodiscard]] bool isEmpty() const noexcept {
      return (flags & kFlagEmpty) != 0;
    }
  };

  [[nodiscard]] const MaskEntry *findEntry(uint32_t spriteId) const noexcept;
  [[nodiscard]] MaskEntry &getOrCreateEntry(uint32_t spriteId, bool &is_new);

  std::vector<MaskEntry> direct_lookup_;
  Core::FlatHashMap<uint32_t, MaskEntry> sparse_lookup_;
  std::vector<uint64_t> bit_slab_;
  size_t entry_count_ = 0;
};

} // namespace MapEditor::Rendering
