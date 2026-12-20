#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include <algorithm>
#include <limits>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] constexpr size_t wordsForPixels(size_t pixel_count) noexcept {
  return (pixel_count + 63u) >> 6;
}

} // namespace

const SpriteAlphaMaskCache::MaskEntry *
SpriteAlphaMaskCache::findEntry(uint32_t spriteId) const noexcept {
  if (spriteId == 0) {
    return nullptr;
  }
  if (spriteId < kDirectLookupLimit) {
    if (spriteId >= direct_lookup_.size()) {
      return nullptr;
    }
    const MaskEntry &entry = direct_lookup_[spriteId];
    return entry.isPresent() ? &entry : nullptr;
  }
  const MaskEntry *entry = sparse_lookup_.find(spriteId);
  return (entry && entry->isPresent()) ? entry : nullptr;
}

SpriteAlphaMaskCache::MaskEntry &
SpriteAlphaMaskCache::getOrCreateEntry(uint32_t spriteId, bool &is_new) {
  if (spriteId < kDirectLookupLimit) {
    const size_t needed = static_cast<size_t>(spriteId) + 1u;
    if (needed > direct_lookup_.size()) {
      if (needed > direct_lookup_.capacity()) {
        const size_t next_cap = std::min<size_t>(
            kDirectLookupLimit,
            std::max<size_t>(needed,
                             std::max<size_t>(1024u,
                                              direct_lookup_.capacity() * 2u)));
        direct_lookup_.reserve(next_cap);
      }
      direct_lookup_.resize(needed);
    }
    MaskEntry &entry = direct_lookup_[spriteId];
    is_new = !entry.isPresent();
    return entry;
  }

  auto [ptr, inserted] = sparse_lookup_.tryEmplace(spriteId);
  is_new = inserted || !ptr->isPresent();
  return *ptr;
}

void SpriteAlphaMaskCache::storeFromRgba(uint32_t spriteId, uint16_t width,
                                         uint16_t height,
                                         std::span<const uint8_t> rgba) {
  if (spriteId == 0 || width == 0 || height == 0) {
    return;
  }

  const size_t pixel_count =
      static_cast<size_t>(width) * static_cast<size_t>(height);
  const size_t required_bytes = pixel_count * 4u;
  if (rgba.size() < required_bytes) {
    return;
  }

  // Pass 1: find maximum alpha for adaptive threshold & empty-sprite fast path.
  uint8_t max_alpha = 0;
  const uint8_t *data = rgba.data();
  for (size_t i = 0; i < pixel_count; ++i) {
    const uint8_t a = data[i * 4u + 3u];
    if (a > max_alpha) {
      max_alpha = a;
      if (max_alpha > kAlphaThreshold) {
        break;
      }
    }
  }

  bool is_new = false;
  if (max_alpha <= kTranslucentAlphaThreshold) {
    MaskEntry &entry = getOrCreateEntry(spriteId, is_new);
    if (is_new) {
      ++entry_count_;
    }
    entry.slab_offset = 0;
    entry.width = width;
    entry.height = height;
    entry.flags = kFlagPresent | kFlagEmpty;
    return;
  }

  const uint8_t threshold = (max_alpha > kAlphaThreshold)
                                ? kAlphaThreshold
                                : kTranslucentAlphaThreshold;
  const size_t word_count = wordsForPixels(pixel_count);

  const MaskEntry *existing = findEntry(spriteId);
  const size_t prev_words =
      (existing && !existing->isEmpty())
          ? wordsForPixels(static_cast<size_t>(existing->width) *
                           static_cast<size_t>(existing->height))
          : 0u;

  size_t slab_offset = 0;
  if (prev_words == word_count && prev_words > 0) {
    slab_offset = existing->slab_offset;
    std::fill_n(bit_slab_.data() + slab_offset, word_count, uint64_t{0});
  } else {
    if (bit_slab_.size() >
        static_cast<size_t>(std::numeric_limits<uint32_t>::max()) - word_count) {
      return;
    }
    slab_offset = bit_slab_.size();
    bit_slab_.resize(slab_offset + word_count, uint64_t{0});
  }

  MaskEntry &entry = getOrCreateEntry(spriteId, is_new);
  if (is_new) {
    ++entry_count_;
  }

  uint64_t *dst = bit_slab_.data() + slab_offset;
  for (size_t i = 0; i < pixel_count; ++i) {
    if (data[i * 4u + 3u] > threshold) {
      dst[i >> 6] |= (uint64_t{1} << (i & 63u));
    }
  }

  entry.slab_offset = static_cast<uint32_t>(slab_offset);
  entry.width = width;
  entry.height = height;
  entry.flags = kFlagPresent;
}

bool SpriteAlphaMaskCache::hasMask(uint32_t spriteId) const noexcept {
  return findEntry(spriteId) != nullptr;
}

bool SpriteAlphaMaskCache::isPixelOpaque(uint32_t spriteId, int px,
                                         int py) const noexcept {
  const MaskEntry *entry = findEntry(spriteId);
  if (!entry || entry->isEmpty()) {
    return false;
  }
  if (px < 0 || py < 0 || px >= static_cast<int>(entry->width) ||
      py >= static_cast<int>(entry->height)) {
    return false;
  }

  const size_t bit_idx = static_cast<size_t>(py) *
                             static_cast<size_t>(entry->width) +
                         static_cast<size_t>(px);
  const uint64_t word = bit_slab_[entry->slab_offset + (bit_idx >> 6)];
  return (word & (uint64_t{1} << (bit_idx & 63u))) != 0;
}

bool SpriteAlphaMaskCache::isPixelOpaqueInRadius(
    uint32_t spriteId, int px, int py, int chebyshevRadius) const noexcept {
  const MaskEntry *entry = findEntry(spriteId);
  if (!entry || entry->isEmpty()) {
    return false;
  }

  if (chebyshevRadius <= 0) {
    if (px < 0 || py < 0 || px >= static_cast<int>(entry->width) ||
        py >= static_cast<int>(entry->height)) {
      return false;
    }
    const size_t bit_idx = static_cast<size_t>(py) *
                               static_cast<size_t>(entry->width) +
                           static_cast<size_t>(px);
    return (bit_slab_[entry->slab_offset + (bit_idx >> 6)] &
            (uint64_t{1} << (bit_idx & 63u))) != 0;
  }

  const int64_t r = static_cast<int64_t>(chebyshevRadius);
  const int64_t px64 = static_cast<int64_t>(px);
  const int64_t py64 = static_cast<int64_t>(py);
  const int64_t w_max = static_cast<int64_t>(entry->width) - 1;
  const int64_t h_max = static_cast<int64_t>(entry->height) - 1;
  const int64_t lo_x = std::max<int64_t>(0, px64 - r);
  const int64_t hi_x = std::min<int64_t>(w_max, px64 + r);
  const int64_t lo_y = std::max<int64_t>(0, py64 - r);
  const int64_t hi_y = std::min<int64_t>(h_max, py64 + r);
  if (lo_x > hi_x || lo_y > hi_y) {
    return false;
  }
  const int min_x = static_cast<int>(lo_x);
  const int max_x = static_cast<int>(hi_x);
  const int min_y = static_cast<int>(lo_y);
  const int max_y = static_cast<int>(hi_y);

  const uint64_t *slab = bit_slab_.data() + entry->slab_offset;
  const size_t w = entry->width;
  for (int y = min_y; y <= max_y; ++y) {
    const size_t row_base = static_cast<size_t>(y) * w;
    const size_t start_bit = row_base + static_cast<size_t>(min_x);
    const size_t end_bit = row_base + static_cast<size_t>(max_x);
    const size_t start_word = start_bit >> 6;
    const size_t end_word = end_bit >> 6;

    if (start_word == end_word) {
      const unsigned lo = static_cast<unsigned>(start_bit & 63u);
      const unsigned count = static_cast<unsigned>(end_bit - start_bit + 1u);
      const uint64_t mask = (count >= 64u)
                                ? ~uint64_t{0}
                                : (((uint64_t{1} << count) - 1u) << lo);
      if ((slab[start_word] & mask) != 0) {
        return true;
      }
    } else {
      const unsigned first_lo = static_cast<unsigned>(start_bit & 63u);
      const uint64_t first_mask = (~uint64_t{0}) << first_lo;
      if ((slab[start_word] & first_mask) != 0) {
        return true;
      }
      for (size_t wi = start_word + 1u; wi < end_word; ++wi) {
        if (slab[wi] != 0) {
          return true;
        }
      }
      const unsigned last_hi = static_cast<unsigned>(end_bit & 63u);
      const uint64_t last_mask = (last_hi == 63u)
                                     ? ~uint64_t{0}
                                     : ((uint64_t{1} << (last_hi + 1u)) - 1u);
      if ((slab[end_word] & last_mask) != 0) {
        return true;
      }
    }
  }
  return false;
}

std::pair<uint16_t, uint16_t>
SpriteAlphaMaskCache::getDimensions(uint32_t spriteId) const noexcept {
  const MaskEntry *entry = findEntry(spriteId);
  if (!entry) {
    return {0u, 0u};
  }
  return {entry->width, entry->height};
}

void SpriteAlphaMaskCache::clear() noexcept {
  direct_lookup_.clear();
  sparse_lookup_.clear();
  bit_slab_.clear();
  entry_count_ = 0;
}

} // namespace MapEditor::Rendering
