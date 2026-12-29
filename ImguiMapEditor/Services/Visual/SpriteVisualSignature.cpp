#include "Services/Visual/SpriteVisualSignature.h"
#include "Utils/OklabColor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace MapEditor::Services::Visual {
namespace {

constexpr size_t kStackPixelLimit = 4096u; // Covers up to 64x64 with zero heap allocations

inline size_t colorBinIndex(size_t li, size_t ai, size_t bi) noexcept {
    return (li * SpriteVisualSignature::kABins + ai) *
               SpriteVisualSignature::kBBins +
           bi;
}

inline void splatAxis(float u, size_t bins, size_t& i0, size_t& i1,
                      float& frac) noexcept {
    const float max_idx = static_cast<float>(bins - 1);
    const float clamped = std::clamp(u, 0.0f, 1.0f) * max_idx;
    const float f = std::floor(clamped);
    i0 = static_cast<size_t>(f);
    i1 = std::min(i0 + 1u, bins - 1u);
    frac = clamped - f;
}

inline void splatOklabPixel(std::array<float, SpriteVisualSignature::kColorBins>& hist,
                            float L, float A, float B,
                            float w_px, float chroma_range,
                            float inv_two_chroma) noexcept {
    size_t l0 = 0, l1 = 0, a0 = 0, a1 = 0, b0 = 0, b1 = 0;
    float fl = 0.0f, fa = 0.0f, fb = 0.0f;
    splatAxis(L, SpriteVisualSignature::kLBins, l0, l1, fl);
    splatAxis((A + chroma_range) * inv_two_chroma,
              SpriteVisualSignature::kABins, a0, a1, fa);
    splatAxis((B + chroma_range) * inv_two_chroma,
              SpriteVisualSignature::kBBins, b0, b1, fb);

    const std::array<float, 2> wl{1.0f - fl, fl};
    const std::array<float, 2> wa{1.0f - fa, fa};
    const std::array<float, 2> wb{1.0f - fb, fb};
    const std::array<size_t, 2> ls{l0, l1};
    const std::array<size_t, 2> as{a0, a1};
    const std::array<size_t, 2> bs{b0, b1};

    for (size_t il = 0; il < 2; ++il) {
        for (size_t ia = 0; ia < 2; ++ia) {
            for (size_t ib = 0; ib < 2; ++ib) {
                hist[colorBinIndex(ls[il], as[ia], bs[ib])] +=
                    w_px * wl[il] * wa[ia] * wb[ib];
            }
        }
    }
}

[[nodiscard]] inline float computeShadowWeight(float L,
                                               float dark_ramp_end,
                                               float dark_min_weight) noexcept {
    if (L >= dark_ramp_end) {
        return 1.0f;
    }
    const float ramp_start = dark_ramp_end * 0.5f;
    const float span = std::max(1e-4f, dark_ramp_end - ramp_start);
    const float t = std::clamp((L - ramp_start) / span, 0.0f, 1.0f);
    return dark_min_weight + (1.0f - dark_min_weight) * t;
}

} // namespace

std::optional<uint8_t>
resolveSpriteAlphaThreshold(std::span<const uint8_t> rgba) noexcept {
    const size_t pixel_count = rgba.size() / 4u;
    uint8_t max_alpha = 0u;
    for (size_t i = 0u; i < pixel_count; ++i) {
        const uint8_t a = rgba[i * 4u + 3u];
        if (a > max_alpha) {
            max_alpha = a;
            if (max_alpha > kSpriteOpaqueAlphaThreshold) {
                return kSpriteOpaqueAlphaThreshold;
            }
        }
    }
    if (max_alpha <= kSpriteTranslucentAlphaThreshold) {
        return std::nullopt;
    }
    return kSpriteTranslucentAlphaThreshold;
}

SpriteDarkInkAnalysis
detectDarkInkContour(std::span<SpriteOklabPixel> pixels,
                     int width,
                     int height) noexcept {
    SpriteDarkInkAnalysis out;
    if (width <= 0 || height <= 0) {
        return out;
    }
    const size_t w = static_cast<size_t>(width);
    const size_t pixel_count = w * static_cast<size_t>(height);
    if (pixels.size() < pixel_count) {
        return out;
    }

    float interior_L_sum = 0.0f;
    uint32_t interior_count = 0u;
    float all_L_sum = 0.0f;

    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * w;
        for (int x = 0; x < width; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            SpriteOklabPixel& cur = pixels[idx];
            cur.contour = 0u;
            cur.dark_ink = 0u;
            if (!cur.opaque) {
                continue;
            }
            all_L_sum += cur.L;
            ++out.opaque_count;
            const bool on_edge =
                (x == 0 || x == width - 1 || y == 0 || y == height - 1);
            const bool has_trans_nbr =
                on_edge ||
                !pixels[idx - 1u].opaque ||
                !pixels[idx + 1u].opaque ||
                !pixels[idx - w].opaque ||
                !pixels[idx + w].opaque;
            if (has_trans_nbr) {
                cur.contour = 1u;
                ++out.contour_count;
            } else {
                interior_L_sum += cur.L;
                ++interior_count;
            }
        }
    }

    if (out.opaque_count == 0u) {
        return out;
    }

    const float mean_interior_L =
        interior_count > 0u
            ? (interior_L_sum / static_cast<float>(interior_count))
            : (all_L_sum / static_cast<float>(out.opaque_count));

    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * w;
        for (int x = 0; x < width; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            SpriteOklabPixel& cur = pixels[idx];
            if (!cur.contour || cur.L >= 0.28f) {
                continue;
            }
            float max_int_L = -1.0f;
            bool has_int_nbr = false;
            for (int dy = -1; dy <= 1; ++dy) {
                const int ny = y + dy;
                if (ny < 0 || ny >= height) continue;
                const size_t nrow = static_cast<size_t>(ny) * w;
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int nx = x + dx;
                    if (nx < 0 || nx >= width) continue;
                    const SpriteOklabPixel& nbr =
                        pixels[nrow + static_cast<size_t>(nx)];
                    if (nbr.opaque && !nbr.contour) {
                        has_int_nbr = true;
                        if (nbr.L > max_int_L) {
                            max_int_L = nbr.L;
                        }
                    }
                }
            }
            if ((has_int_nbr && (cur.L + 0.08f < max_int_L)) ||
                (cur.L < 0.15f && mean_interior_L > 0.30f)) {
                cur.dark_ink = 1u;
                ++out.dark_ink_count;
            }
        }
    }

    return out;
}

SpriteVisualSignature SpriteVisualSignature::computeFromRgba(
    uint16_t width, uint16_t height, std::span<const uint8_t> rgba) {
    return computeFromRgba(width, height, rgba, VisualSignatureOptions{});
}

SpriteVisualSignature SpriteVisualSignature::computeFromRgba(
    uint16_t width, uint16_t height, std::span<const uint8_t> rgba,
    const VisualSignatureOptions& opts) {
    SpriteVisualSignature sig;
    if (width == 0 || height == 0) {
        return sig;
    }
    const size_t pixel_count = static_cast<size_t>(width) * height;
    if (rgba.size() < pixel_count * 4u) {
        return sig;
    }

    const auto alpha_thresh_opt =
        resolveSpriteAlphaThreshold(rgba.subspan(0u, pixel_count * 4u));
    if (!alpha_thresh_opt) {
        return sig;
    }
    const uint8_t alpha_thresh = *alpha_thresh_opt;

    const float chroma_range =
        (std::isfinite(opts.chroma_range) && opts.chroma_range > 1e-4f)
            ? opts.chroma_range
            : 0.16f;
    const float inv_two_chroma = 1.0f / (2.0f * chroma_range);
    const float dark_ramp_end =
        std::isfinite(opts.dark_ramp_end)
            ? std::clamp(opts.dark_ramp_end, 0.0f, 1.0f)
            : 0.08f;
    const float dark_min_weight =
        std::isfinite(opts.dark_min_weight)
            ? std::clamp(opts.dark_min_weight, 0.0f, 1.0f)
            : 0.0f;

    float total_color_w = 0.0f;

    if (!opts.strip_dark_outline) {
        const bool use_legacy_weight =
            (dark_ramp_end <= 0.0801f && dark_min_weight <= 1e-6f);
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t off = i * 4u;
            if (rgba[off + 3u] <= alpha_thresh) {
                continue;
            }

            const auto lab = MapEditor::Utils::srgb8ToOklab(
                rgba[off + 0u], rgba[off + 1u], rgba[off + 2u]);

            const float w_px =
                use_legacy_weight
                    ? ((lab.L < 0.08f) ? 0.15f : 1.0f)
                    : computeShadowWeight(lab.L, dark_ramp_end, dark_min_weight);
            if (w_px <= 0.0f) {
                continue;
            }
            total_color_w += w_px;
            splatOklabPixel(sig.color_hist, lab.L, lab.a, lab.b, w_px,
                            chroma_range, inv_two_chroma);
        }
    } else {
        std::array<SpriteOklabPixel, kStackPixelLimit> stack_buf{};
        std::vector<SpriteOklabPixel> heap_buf;
        SpriteOklabPixel* px = stack_buf.data();
        if (pixel_count > kStackPixelLimit) {
            heap_buf.resize(pixel_count);
            px = heap_buf.data();
        }

        const int w = static_cast<int>(width);
        const int h = static_cast<int>(height);
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t off = i * 4u;
            if (rgba[off + 3u] <= alpha_thresh) {
                px[i] = SpriteOklabPixel{};
                continue;
            }
            px[i].opaque = 1u;
            const auto lab = MapEditor::Utils::srgb8ToOklab(
                rgba[off + 0u], rgba[off + 1u], rgba[off + 2u]);
            px[i].L = lab.L;
            px[i].A = lab.a;
            px[i].B = lab.b;
        }

        const SpriteDarkInkAnalysis ink =
            detectDarkInkContour({px, pixel_count}, w, h);

        for (size_t i = 0u; i < pixel_count; ++i) {
            const SpriteOklabPixel& cur = px[i];
            if (!cur.opaque || cur.dark_ink) {
                continue;
            }

            const float w_px =
                computeShadowWeight(cur.L, dark_ramp_end, dark_min_weight);
            if (w_px <= 0.0f) {
                continue;
            }
            total_color_w += w_px;
            splatOklabPixel(sig.color_hist, cur.L, cur.A, cur.B, w_px,
                            chroma_range, inv_two_chroma);
        }

        // Guard against pure pitch-black contour-only sprites producing empty histograms.
        if (total_color_w <= 1e-6f && ink.opaque_count > 0u) {
            sig.color_hist.fill(0.0f);
            total_color_w = 0.0f;
            for (size_t i = 0; i < pixel_count; ++i) {
                if (!px[i].opaque) continue;
                total_color_w += 1.0f;
                splatOklabPixel(sig.color_hist, px[i].L, px[i].A, px[i].B, 1.0f,
                                chroma_range, inv_two_chroma);
            }
        }
    }

    if (!(total_color_w > 0.0f) || !std::isfinite(total_color_w)) {
        return sig;
    }

    const float inv_color = 1.0f / total_color_w;
    for (float& v : sig.color_hist) {
        v *= inv_color;
    }

    sig.valid = true;
    return sig;
}

void SpriteVisualSignature::accumulate(
    const SpriteVisualSignature& other) noexcept {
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
    for (float& v : color_hist) {
        v *= inv_color;
    }

    valid = true;
    return true;
}

SparseOklabHistogram SpriteVisualSignature::toSparseTop24() const noexcept {
    SparseOklabHistogram out;
    if (!valid) {
        return out;
    }

    struct BinWeight {
        uint16_t bin = 0;
        float weight = 0.0f;
    };
    std::array<BinWeight, kColorBins> nonzero{};
    size_t nz_count = 0;
    for (size_t i = 0; i < kColorBins; ++i) {
        const float w = color_hist[i];
        if (w > 0.0f && std::isfinite(w)) {
            nonzero[nz_count++] = BinWeight{static_cast<uint16_t>(i), w};
        }
    }
    if (nz_count == 0) {
        return out;
    }

    const size_t keep = std::min(nz_count, SparseOklabHistogram::kMaxBins);
    if (nz_count > keep) {
        std::partial_sort(
            nonzero.begin(),
            nonzero.begin() + static_cast<std::ptrdiff_t>(keep),
            nonzero.begin() + static_cast<std::ptrdiff_t>(nz_count),
            [](const BinWeight& a, const BinWeight& b) noexcept {
                if (a.weight != b.weight) {
                    return a.weight > b.weight;
                }
                return a.bin < b.bin;
            });
    }

    double kept_sum = 0.0;
    for (size_t i = 0; i < keep; ++i) {
        kept_sum += static_cast<double>(nonzero[i].weight);
    }
    if (!(kept_sum > 0.0) || !std::isfinite(kept_sum)) {
        return out;
    }

    constexpr uint32_t kScale = SparseOklabHistogram::kWeightScale;
    struct QuantBin {
        uint16_t bin = 0;
        uint32_t q = 0;
        double rem = 0.0;
    };
    std::array<QuantBin, SparseOklabHistogram::kMaxBins> quant{};
    uint32_t q_sum = 0;
    for (size_t i = 0; i < keep; ++i) {
        const double exact =
            (static_cast<double>(nonzero[i].weight) / kept_sum) *
            static_cast<double>(kScale);
        const uint32_t fl = static_cast<uint32_t>(std::floor(exact));
        quant[i] = QuantBin{nonzero[i].bin, fl, exact - static_cast<double>(fl)};
        q_sum += fl;
    }

    uint32_t deficit = (q_sum < kScale) ? (kScale - q_sum) : 0u;
    if (deficit > 0u) {
        std::array<size_t, SparseOklabHistogram::kMaxBins> order{};
        for (size_t i = 0; i < keep; ++i) {
            order[i] = i;
        }
        std::sort(order.begin(),
                  order.begin() + static_cast<std::ptrdiff_t>(keep),
                  [&](size_t lhs, size_t rhs) noexcept {
                      if (quant[lhs].rem != quant[rhs].rem) {
                          return quant[lhs].rem > quant[rhs].rem;
                      }
                      return quant[lhs].bin < quant[rhs].bin;
                  });
        for (size_t i = 0; i < keep && deficit > 0u; ++i) {
            ++quant[order[i]].q;
            --deficit;
        }
    }

    size_t out_count = 0;
    for (size_t i = 0; i < keep; ++i) {
        if (quant[i].q > 0u) {
            out.bins[out_count++] = {
                quant[i].bin,
                static_cast<uint16_t>(std::min<uint32_t>(quant[i].q, kScale))};
        }
    }
    std::sort(out.bins.begin(),
              out.bins.begin() + static_cast<std::ptrdiff_t>(out_count),
              [](const std::pair<uint16_t, uint16_t>& a,
                 const std::pair<uint16_t, uint16_t>& b) noexcept {
                  return a.first < b.first;
              });
    out.count = static_cast<uint8_t>(out_count);
    return out;
}

SpriteVisualSignature SpriteVisualSignature::pool(
    std::span<const SpriteVisualSignature* const> signatures) {
    SpriteVisualSignature out;
    for (const auto* s : signatures) {
        if (s) {
            out.accumulate(*s);
        }
    }
    (void)out.finalizeAccumulated();
    return out;
}

float SpriteVisualSignature::computeSimilarity(
    const SpriteVisualSignature& a, const SpriteVisualSignature& b) noexcept {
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

float SpriteVisualSignature::computeSparseSimilarity(
    const SparseOklabHistogram& a, const SparseOklabHistogram& b) noexcept {
    return computeSparseSimilarity(a.activeBins(), b.activeBins());
}

float SpriteVisualSignature::computeSparseSimilarity(
    std::span<const std::pair<uint16_t, uint16_t>> a,
    std::span<const std::pair<uint16_t, uint16_t>> b) noexcept {
    if (a.empty() || b.empty()) {
        return 0.0f;
    }
    uint64_t sum_a = 0;
    for (const auto& [_, w] : a) {
        sum_a += w;
    }
    uint64_t sum_b = 0;
    for (const auto& [_, w] : b) {
        sum_b += w;
    }
    if (sum_a == 0u || sum_b == 0u) {
        return 0.0f;
    }

    double bc_num = 0.0;
    size_t ia = 0;
    size_t ib = 0;
    while (ia < a.size() && ib < b.size()) {
        if (a[ia].first == b[ib].first) {
            bc_num += std::sqrt(static_cast<double>(a[ia].second) *
                                static_cast<double>(b[ib].second));
            ++ia;
            ++ib;
        } else if (a[ia].first < b[ib].first) {
            ++ia;
        } else {
            ++ib;
        }
    }

    const double denom =
        std::sqrt(static_cast<double>(sum_a) * static_cast<double>(sum_b));
    if (!(denom > 0.0)) {
        return 0.0f;
    }
    const float bc = std::clamp(static_cast<float>(bc_num / denom), 0.0f, 1.0f);
    return bc * bc;
}

} // namespace MapEditor::Services::Visual
