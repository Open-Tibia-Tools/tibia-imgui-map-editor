#include "Services/Visual/SpriteVisualSignature.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace MapEditor::Services::Visual {
namespace {

constexpr uint8_t kAlphaThreshold = 32;
constexpr uint8_t kTranslucentAlphaThreshold = 2;
constexpr size_t kStackPixelLimit = 4096u; // Covers up to 64x64 with zero heap allocations

struct OklabPixel {
    float L = 0.0f;
    float A = 0.0f;
    float B = 0.0f;
    uint8_t opaque = 0u;
    uint8_t contour = 0u;
};

const std::array<float, 256>& srgbToLinearTable() noexcept {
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

inline void splatAxis(float u, size_t bins, size_t& i0, size_t& i1,
                      float& frac) noexcept {
    const float max_idx = static_cast<float>(bins - 1);
    const float clamped = std::clamp(u, 0.0f, 1.0f) * max_idx;
    const float f = std::floor(clamped);
    i0 = static_cast<size_t>(f);
    i1 = std::min(i0 + 1u, bins - 1u);
    frac = clamped - f;
}

inline void rgbToOklab(uint8_t r8, uint8_t g8, uint8_t b8,
                       const std::array<float, 256>& lin_lut,
                       float& out_L, float& out_A, float& out_B) noexcept {
    const float r = lin_lut[r8];
    const float g = lin_lut[g8];
    const float b = lin_lut[b8];

    const float l = std::cbrtf(0.4122214708f * r + 0.5363325363f * g +
                               0.0514459929f * b);
    const float m = std::cbrtf(0.2119034982f * r + 0.6806995451f * g +
                               0.1073969566f * b);
    const float s = std::cbrtf(0.0883024619f * r + 0.2817188376f * g +
                               0.6299787005f * b);

    out_L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    out_A = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    out_B = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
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

    const auto& lin_lut = srgbToLinearTable();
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

            float L = 0.0f, A = 0.0f, B = 0.0f;
            rgbToOklab(rgba[off + 0u], rgba[off + 1u], rgba[off + 2u],
                       lin_lut, L, A, B);

            const float w_px =
                use_legacy_weight
                    ? ((L < 0.08f) ? 0.15f : 1.0f)
                    : computeShadowWeight(L, dark_ramp_end, dark_min_weight);
            if (w_px <= 0.0f) {
                continue;
            }
            total_color_w += w_px;
            splatOklabPixel(sig.color_hist, L, A, B, w_px,
                            chroma_range, inv_two_chroma);
        }
    } else {
        std::array<OklabPixel, kStackPixelLimit> stack_buf{};
        std::vector<OklabPixel> heap_buf;
        OklabPixel* px = stack_buf.data();
        if (pixel_count > kStackPixelLimit) {
            heap_buf.resize(pixel_count);
            px = heap_buf.data();
        }

        const int w = static_cast<int>(width);
        const int h = static_cast<int>(height);
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t off = i * 4u;
            if (rgba[off + 3u] <= alpha_thresh) {
                px[i] = OklabPixel{};
                continue;
            }
            px[i].opaque = 1u;
            px[i].contour = 0u;
            rgbToOklab(rgba[off + 0u], rgba[off + 1u], rgba[off + 2u],
                       lin_lut, px[i].L, px[i].A, px[i].B);
        }

        float interior_L_sum = 0.0f;
        uint32_t interior_count = 0u;
        float all_L_sum = 0.0f;
        uint32_t all_count = 0u;

        for (int y = 0; y < h; ++y) {
            const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
            for (int x = 0; x < w; ++x) {
                const size_t idx = row + static_cast<size_t>(x);
                if (!px[idx].opaque) {
                    continue;
                }
                all_L_sum += px[idx].L;
                ++all_count;
                const bool on_edge = (x == 0 || x == w - 1 || y == 0 || y == h - 1);
                const bool has_trans_nbr =
                    on_edge ||
                    !px[idx - 1u].opaque ||
                    !px[idx + 1u].opaque ||
                    !px[idx - static_cast<size_t>(w)].opaque ||
                    !px[idx + static_cast<size_t>(w)].opaque;
                if (has_trans_nbr) {
                    px[idx].contour = 1u;
                } else {
                    interior_L_sum += px[idx].L;
                    ++interior_count;
                }
            }
        }

        const float mean_interior_L =
            interior_count > 0u
                ? (interior_L_sum / static_cast<float>(interior_count))
                : (all_count > 0u ? (all_L_sum / static_cast<float>(all_count)) : 0.0f);

        for (int y = 0; y < h; ++y) {
            const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
            for (int x = 0; x < w; ++x) {
                const size_t idx = row + static_cast<size_t>(x);
                const OklabPixel& cur = px[idx];
                if (!cur.opaque) {
                    continue;
                }

                bool is_dark_ink = false;
                if (cur.contour && cur.L < 0.28f) {
                    float max_int_L = -1.0f;
                    bool has_int_nbr = false;
                    for (int dy = -1; dy <= 1; ++dy) {
                        const int ny = y + dy;
                        if (ny < 0 || ny >= h) continue;
                        const size_t nrow =
                            static_cast<size_t>(ny) * static_cast<size_t>(w);
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            const int nx = x + dx;
                            if (nx < 0 || nx >= w) continue;
                            const OklabPixel& nbr = px[nrow + static_cast<size_t>(nx)];
                            if (nbr.opaque && !nbr.contour) {
                                has_int_nbr = true;
                                if (nbr.L > max_int_L) {
                                    max_int_L = nbr.L;
                                }
                            }
                        }
                    }
                    is_dark_ink =
                        (has_int_nbr && (cur.L + 0.08f < max_int_L)) ||
                        (cur.L < 0.15f && mean_interior_L > 0.30f);
                }

                if (is_dark_ink) {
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
        }

        // Guard against pure pitch-black contour-only sprites producing empty histograms.
        if (total_color_w <= 1e-6f && all_count > 0u) {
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
