#include "SpriteVisualSignatureCache.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace MapEditor::Rendering {

namespace {

constexpr uint8_t kAlphaThreshold = 32;
constexpr uint8_t kTranslucentAlphaThreshold = 2;

const std::array<float, 256> &srgbToLinearTable() noexcept {
  static const std::array<float, 256> kTable = []() {
    std::array<float, 256> t{};
    for (size_t i = 0; i < 256; ++i) {
      const float c = static_cast<float>(i) / 255.0f;
      t[i] = (c <= 0.04045f) ? (c / 12.92f)
                             : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    return t;
  }();
  return kTable;
}

inline size_t colorBinIndex(size_t li, size_t ai, size_t bi) noexcept {
  return (li * SpriteVisualSignature::kABins + ai) *
             SpriteVisualSignature::kBBins +
         bi;
}

inline void splatAxis(float u, size_t bins, size_t &i0, size_t &i1,
                      float &frac) noexcept {
  const float max_idx = static_cast<float>(bins - 1);
  const float clamped = std::clamp(u, 0.0f, 1.0f) * max_idx;
  const float f = std::floor(clamped);
  i0 = static_cast<size_t>(f);
  i1 = std::min(i0 + 1u, bins - 1u);
  frac = clamped - f;
}

} // namespace

SpriteVisualSignature SpriteVisualSignature::computeFromRgba(
    uint16_t width, uint16_t height, std::span<const uint8_t> rgba) {
  SpriteVisualSignature sig;
  if (width == 0 || height == 0) {
    return sig;
  }
  const size_t pixel_count = static_cast<size_t>(width) * height;
  if (rgba.size() < pixel_count * 4u) {
    return sig;
  }

  uint8_t max_alpha = 0;
  for (size_t i = 0; i < pixel_count; ++i) {
    const uint8_t a = rgba[i * 4u + 3u];
    if (a > max_alpha) {
      max_alpha = a;
      if (max_alpha > kAlphaThreshold) {
        break;
      }
    }
  }
  if (max_alpha <= kTranslucentAlphaThreshold) {
    return sig;
  }
  const uint8_t alpha_thresh =
      (max_alpha > kAlphaThreshold) ? kAlphaThreshold
                                    : kTranslucentAlphaThreshold;

  const auto &lin_lut = srgbToLinearTable();
  float total_color_w = 0.0f;

  for (size_t i = 0; i < pixel_count; ++i) {
    const size_t off = i * 4u;
    if (rgba[off + 3u] <= alpha_thresh) {
      continue;
    }

    const float r = lin_lut[rgba[off + 0u]];
    const float g = lin_lut[rgba[off + 1u]];
    const float b = lin_lut[rgba[off + 2u]];

    const float l = std::cbrtf(0.4122214708f * r + 0.5363325363f * g +
                               0.0514459929f * b);
    const float m = std::cbrtf(0.2119034982f * r + 0.6806995451f * g +
                               0.1073969566f * b);
    const float s = std::cbrtf(0.0883024619f * r + 0.2817188376f * g +
                               0.6299787005f * b);

    const float L =
        0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    const float A =
        1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    const float B =
        0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;

    const float w_px = (L < 0.08f) ? 0.15f : 1.0f;
    total_color_w += w_px;

    size_t l0 = 0, l1 = 0, a0 = 0, a1 = 0, b0 = 0, b1 = 0;
    float fl = 0.0f, fa = 0.0f, fb = 0.0f;
    splatAxis(L, kLBins, l0, l1, fl);
    splatAxis((A + 0.16f) / 0.32f, kABins, a0, a1, fa);
    splatAxis((B + 0.16f) / 0.32f, kBBins, b0, b1, fb);

    const float wl[2] = {1.0f - fl, fl};
    const float wa[2] = {1.0f - fa, fa};
    const float wb[2] = {1.0f - fb, fb};
    const size_t ls[2] = {l0, l1};
    const size_t as[2] = {a0, a1};
    const size_t bs[2] = {b0, b1};

    for (size_t il = 0; il < 2; ++il) {
      for (size_t ia = 0; ia < 2; ++ia) {
        for (size_t ib = 0; ib < 2; ++ib) {
          sig.color_hist[colorBinIndex(ls[il], as[ia], bs[ib])] +=
              w_px * wl[il] * wa[ia] * wb[ib];
        }
      }
    }
  }

  if (!(total_color_w > 0.0f) || !std::isfinite(total_color_w)) {
    return sig;
  }

  const float inv_color = 1.0f / total_color_w;
  for (float &v : sig.color_hist) {
    v *= inv_color;
  }

  sig.valid = true;
  return sig;
}

void SpriteVisualSignature::accumulate(
    const SpriteVisualSignature &other) noexcept {
  if (!other.valid) {
    return;
  }
  for (size_t i = 0; i < kColorBins; ++i) {
    color_hist[i] += other.color_hist[i];
  }
}

bool SpriteVisualSignature::finalizeAccumulated() noexcept {
  float color_sum = 0.0f;
  for (float v : color_hist) {
    color_sum += v;
  }
  if (!(color_sum > 0.0f) || !std::isfinite(color_sum)) {
    valid = false;
    return false;
  }
  const float inv_color = 1.0f / color_sum;
  for (float &v : color_hist) {
    v *= inv_color;
  }

  valid = true;
  return true;
}

SpriteVisualSignature SpriteVisualSignature::pool(
    std::span<const SpriteVisualSignature *const> signatures) {
  SpriteVisualSignature out;
  for (const auto *s : signatures) {
    if (s) {
      out.accumulate(*s);
    }
  }
  (void)out.finalizeAccumulated();
  return out;
}

float SpriteVisualSignature::computeSimilarity(
    const SpriteVisualSignature &a, const SpriteVisualSignature &b) noexcept {
  if (!a.valid || !b.valid) {
    return 0.0f;
  }
  float bc_color = 0.0f;
  for (size_t i = 0; i < kColorBins; ++i) {
    bc_color += std::sqrt(std::max(0.0f, a.color_hist[i] * b.color_hist[i]));
  }
  bc_color = std::clamp(bc_color, 0.0f, 1.0f);
  return bc_color * bc_color;
}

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
