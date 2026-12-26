#include "Services/Replace/VisualFeatureExtractor.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Services/Replace/SmartMetaTable.h"
#include "Services/Visual/SpriteVisualSignature.h"
#include "Utils/ItemSpriteRasterizer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

constexpr uint8_t kAlphaOpaqueThreshold = 10u;
constexpr float kQuasiOpaqueFillRatio = 0.96f;
constexpr double kColorPaletteTransparentDiceFloor = 0.25;
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

[[nodiscard]] constexpr bool isQuasiOpaque(
    const Domain::Replace::VisualIndexEntrySnapshot& entry) noexcept {
    return entry.is_opaque || entry.fill_ratio >= kQuasiOpaqueFillRatio;
}

inline void fnvMixByte(uint64_t& h, uint8_t b) noexcept {
    h ^= static_cast<uint64_t>(b);
    h *= kFnvPrime;
}

inline void fnvMixU16(uint64_t& h, uint16_t v) noexcept {
    fnvMixByte(h, static_cast<uint8_t>(v & 0xFFu));
    fnvMixByte(h, static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

inline void fnvMixU32(uint64_t& h, uint32_t v) noexcept {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        fnvMixByte(h, static_cast<uint8_t>((v >> shift) & 0xFFu));
    }
}

inline void fnvMixU64(uint64_t& h, uint64_t v) noexcept {
    for (unsigned shift = 0u; shift < 64u; shift += 8u) {
        fnvMixByte(h, static_cast<uint8_t>((v >> shift) & 0xFFu));
    }
}

[[nodiscard]] constexpr size_t expectedMaskWords(uint16_t width,
                                                 uint16_t height) noexcept {
    const uint64_t pixels =
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    return static_cast<size_t>((pixels + 63u) / 64u);
}

[[nodiscard]] bool isFullyOpaqueRgba(std::span<const uint8_t> rgba) noexcept {
    for (size_t i = 3u; i < rgba.size(); i += 4u) {
        if (rgba[i] <= kAlphaOpaqueThreshold) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] uint64_t calculateAHashRgba(std::span<const uint8_t> rgba,
                                          int w,
                                          int h) noexcept {
    std::array<uint8_t, 64> gray_8x8{};
    double total_brightness = 0.0;
    const float block_w = static_cast<float>(w) / 8.0f;
    const float block_h = static_cast<float>(h) / 8.0f;

    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            double block_sum = 0.0;
            int pixel_count = 0;
            const int start_x = static_cast<int>(static_cast<float>(x) * block_w);
            const int start_y = static_cast<int>(static_cast<float>(y) * block_h);
            const int end_x = static_cast<int>(static_cast<float>(x + 1) * block_w);
            const int end_y = static_cast<int>(static_cast<float>(y + 1) * block_h);

            for (int py = start_y; py < end_y && py < h; ++py) {
                for (int px = start_x; px < end_x && px < w; ++px) {
                    const size_t idx =
                        (static_cast<size_t>(py) * static_cast<size_t>(w) +
                         static_cast<size_t>(px)) * 4u;
                    block_sum += 0.299 * rgba[idx] +
                                 0.587 * rgba[idx + 1u] +
                                 0.114 * rgba[idx + 2u];
                    ++pixel_count;
                }
            }
            const uint8_t avg = static_cast<uint8_t>(
                pixel_count > 0 ? (block_sum / static_cast<double>(pixel_count))
                                : 0.0);
            gray_8x8[static_cast<size_t>(y) * 8u + static_cast<size_t>(x)] = avg;
            total_brightness += static_cast<double>(avg);
        }
    }

    const uint8_t global_avg = static_cast<uint8_t>(total_brightness / 64.0);
    uint64_t hash = 0u;
    for (size_t i = 0u; i < 64u; ++i) {
        if (gray_8x8[i] >= global_avg) {
            hash |= (uint64_t{1} << i);
        }
    }
    return hash;
}

[[nodiscard]] uint64_t calculateDHashRgba(std::span<const uint8_t> rgba,
                                          int w,
                                          int h) noexcept {
    std::array<double, 72> gray_9x8{};
    const float block_w = static_cast<float>(w) / 9.0f;
    const float block_h = static_cast<float>(h) / 8.0f;

    for (int y = 0; y < 8; ++y) {
        const int start_y = std::clamp(
            static_cast<int>(static_cast<float>(y) * block_h), 0, h - 1);
        const int end_y = std::clamp(
            std::max(start_y + 1,
                     static_cast<int>(static_cast<float>(y + 1) * block_h)),
            start_y + 1, h);

        for (int x = 0; x < 9; ++x) {
            const int start_x = std::clamp(
                static_cast<int>(static_cast<float>(x) * block_w), 0, w - 1);
            const int end_x = std::clamp(
                std::max(start_x + 1,
                         static_cast<int>(static_cast<float>(x + 1) * block_w)),
                start_x + 1, w);

            double block_sum = 0.0;
            int pixel_count = 0;
            for (int py = start_y; py < end_y; ++py) {
                for (int px = start_x; px < end_x; ++px) {
                    const size_t idx =
                        (static_cast<size_t>(py) * static_cast<size_t>(w) +
                         static_cast<size_t>(px)) * 4u;
                    const double gray =
                        rgba[idx + 3u] > kAlphaOpaqueThreshold
                            ? (0.299 * rgba[idx] + 0.587 * rgba[idx + 1u] +
                               0.114 * rgba[idx + 2u])
                            : 0.0;
                    block_sum += gray;
                    ++pixel_count;
                }
            }
            gray_9x8[static_cast<size_t>(y) * 9u + static_cast<size_t>(x)] =
                pixel_count > 0 ? (block_sum / static_cast<double>(pixel_count))
                                : 0.0;
        }
    }

    uint64_t hash = 0u;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const size_t base = static_cast<size_t>(y) * 9u + static_cast<size_t>(x);
            // Small epsilon guards against IEEE-754 ULP noise when 3-pixel and
            // 4-pixel box columns average identical solid-color pixels.
            if (gray_9x8[base] > gray_9x8[base + 1u] + 1e-6) {
                hash |= (uint64_t{1} << (static_cast<size_t>(y) * 8u +
                                         static_cast<size_t>(x)));
            }
        }
    }
    return hash;
}

[[nodiscard]] std::vector<uint64_t> extractPackedMaskRgba(
    std::span<const uint8_t> rgba,
    uint32_t& out_true_pixels) {
    const size_t pixel_count = rgba.size() / 4u;
    std::vector<uint64_t> mask((pixel_count + 63u) / 64u, 0u);
    uint32_t true_pixels = 0u;
    for (size_t i = 0u; i < pixel_count; ++i) {
        if (rgba[i * 4u + 3u] > kAlphaOpaqueThreshold) {
            mask[i >> 6u] |= (uint64_t{1} << (i & 63u));
            ++true_pixels;
        }
    }
    out_true_pixels = true_pixels;
    return mask;
}

[[nodiscard]] inline bool maskBit(const std::vector<uint64_t>& mask,
                                  int x,
                                  int y,
                                  int width) noexcept {
    const size_t index =
        static_cast<size_t>(y) * static_cast<size_t>(width) +
        static_cast<size_t>(x);
    return ((mask[index >> 6u] >> (index & 63u)) & uint64_t{1}) != 0u;
}

[[nodiscard]] std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>
buildCanonicalMask32x32(const std::vector<uint64_t>& src_mask,
                        int src_w,
                        int src_h) noexcept {
    std::array<uint64_t, Domain::Replace::kCanonicalMaskWords> dst{};
    if (src_w <= 0 || src_h <= 0) {
        return dst;
    }
    if (src_w == 32 && src_h == 32 &&
        src_mask.size() == Domain::Replace::kCanonicalMaskWords) {
        std::copy(src_mask.begin(), src_mask.end(), dst.begin());
        return dst;
    }
    if (src_mask.size() * 64u <
        static_cast<size_t>(src_w) * static_cast<size_t>(src_h)) {
        return dst;
    }

    for (int y = 0; y < 32; ++y) {
        const int sy = std::clamp((y * src_h) / 32, 0, src_h - 1);
        for (int x = 0; x < 32; ++x) {
            const int sx = std::clamp((x * src_w) / 32, 0, src_w - 1);
            if (maskBit(src_mask, sx, sy, src_w)) {
                const size_t idx =
                    static_cast<size_t>(y) * 32u + static_cast<size_t>(x);
                dst[idx >> 6u] |= (uint64_t{1} << (idx & 63u));
            }
        }
    }
    return dst;
}

[[nodiscard]] uint64_t intersectionCount(
    const std::vector<uint64_t>& a,
    const std::vector<uint64_t>& b) noexcept {
    const size_t words = std::min(a.size(), b.size());
    uint64_t count = 0u;
    for (size_t i = 0u; i < words; ++i) {
        count += static_cast<uint64_t>(std::popcount(a[i] & b[i]));
    }
    return count;
}

[[nodiscard]] uint64_t popCount(const std::vector<uint64_t>& mask) noexcept {
    uint64_t count = 0u;
    for (const uint64_t word : mask) {
        count += static_cast<uint64_t>(std::popcount(word));
    }
    return count;
}

[[nodiscard]] std::vector<uint64_t> resizePackedMask(
    const std::vector<uint64_t>& src,
    int src_w,
    int src_h,
    int dst_w,
    int dst_h) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return {};
    }
    if (src.size() * 64u <
        static_cast<size_t>(src_w) * static_cast<size_t>(src_h)) {
        return {};
    }

    std::vector<uint64_t> dst(
        (static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) + 63u) / 64u,
        0u);
    for (int y = 0; y < dst_h; ++y) {
        const int sy = std::clamp((y * src_h) / dst_h, 0, src_h - 1);
        for (int x = 0; x < dst_w; ++x) {
            const int sx = std::clamp((x * src_w) / dst_w, 0, src_w - 1);
            if (maskBit(src, sx, sy, src_w)) {
                const size_t index =
                    static_cast<size_t>(y) * static_cast<size_t>(dst_w) +
                    static_cast<size_t>(x);
                dst[index >> 6u] |= (uint64_t{1} << (index & 63u));
            }
        }
    }
    return dst;
}

[[nodiscard]] double computeFullResDice(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    double min_dice) noexcept {
    // Q7 fix: upper-bound Dice pre-prune ONLY when dimensions match.
    if (src.width == tgt.width && src.height == tgt.height) {
        const uint64_t src_ones = src.true_pixels;
        const uint64_t tgt_ones = tgt.true_pixels;
        const uint64_t total_ones = src_ones + tgt_ones;
        if (total_ones == 0u) {
            return 0.0;
        }
        if ((2.0 * static_cast<double>(std::min(src_ones, tgt_ones))) /
                static_cast<double>(total_ones) <
            min_dice) {
            return 0.0;
        }
        const uint64_t tp = intersectionCount(src.packed_mask, tgt.packed_mask);
        return tp > 0u
                   ? (2.0 * static_cast<double>(tp)) / static_cast<double>(total_ones)
                   : 0.0;
    }

    const int dst_w = static_cast<int>(std::max(src.width, tgt.width));
    const int dst_h = static_cast<int>(std::max(src.height, tgt.height));
    const bool resize_src = (src.width != dst_w || src.height != dst_h);
    const bool resize_tgt = (tgt.width != dst_w || tgt.height != dst_h);
    std::vector<uint64_t> resized_src;
    std::vector<uint64_t> resized_tgt;
    if (resize_src) {
        resized_src =
            resizePackedMask(src.packed_mask, src.width, src.height, dst_w, dst_h);
    }
    if (resize_tgt) {
        resized_tgt =
            resizePackedMask(tgt.packed_mask, tgt.width, tgt.height, dst_w, dst_h);
    }
    const auto& m1 = resize_src ? resized_src : src.packed_mask;
    const auto& m2 = resize_tgt ? resized_tgt : tgt.packed_mask;
    if (m1.empty() || m2.empty() || m1.size() != m2.size()) {
        return 0.0;
    }
    const uint64_t tp = intersectionCount(m1, m2);
    if (tp == 0u) {
        return 0.0;
    }
    const uint64_t resized_ones = popCount(m1) + popCount(m2);
    return resized_ones > 0u
               ? (2.0 * static_cast<double>(tp)) / static_cast<double>(resized_ones)
               : 0.0;
}

[[nodiscard]] double computeColorSimilarity(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt) noexcept {
    const auto src_bins = std::span<const std::pair<uint16_t, uint16_t>>(
        src.oklab_bins.data(),
        std::min<size_t>(src.oklab_bin_count,
                         Domain::Replace::kVisualIndexSparseOklabBins));
    const auto tgt_bins = std::span<const std::pair<uint16_t, uint16_t>>(
        tgt.oklab_bins.data(),
        std::min<size_t>(tgt.oklab_bin_count,
                         Domain::Replace::kVisualIndexSparseOklabBins));
    return static_cast<double>(
        Services::Visual::SpriteVisualSignature::computeSparseSimilarity(
            src_bins, tgt_bins));
}

[[nodiscard]] double computeStructuralSimilarity(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt) noexcept {
    const double dhash_sim =
        1.0 - (static_cast<double>(std::popcount(src.d_hash ^ tgt.d_hash)) / 64.0);
    const double ahash_sim =
        1.0 - (static_cast<double>(std::popcount(src.a_hash ^ tgt.a_hash)) / 64.0);
    return 0.50 * dhash_sim + 0.50 * ahash_sim;
}

[[nodiscard]] double scoreReduxClassic(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    double min_score) noexcept {
    if (src.is_opaque != tgt.is_opaque) {
        return 0.0;
    }

    if (src.is_opaque) {
        const int dist = std::popcount(src.a_hash ^ tgt.a_hash);
        return 1.0 - (static_cast<double>(dist) / 64.0);
    }

    return computeFullResDice(src, tgt, min_score);
}

[[nodiscard]] double scoreOklabHybrid(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    Domain::Replace::SimilarityProfile profile,
    double min_score,
    const SmartMetaEntry* src_meta,
    const SmartMetaEntry* tgt_meta) noexcept {
    const bool src_quasi_opaque = isQuasiOpaque(src);
    if (src_quasi_opaque != isQuasiOpaque(tgt)) {
        return 0.0;
    }

    const bool has_meta =
        src_meta != nullptr && tgt_meta != nullptr && src_meta->valid && tgt_meta->valid;
    const bool src_has_name = has_meta && src_meta->name_token_count > 0u;

    if (src_quasi_opaque) {
        const double s_color = computeColorSimilarity(src, tgt);
        const double s_struct = computeStructuralSimilarity(src, tgt);
        const double s_attr =
            has_meta ? computeSmartAttributeSimilarity(*src_meta, *tgt_meta) : 1.0;
        const double s_name =
            src_has_name ? computeSmartNameSimilarity(*src_meta, *tgt_meta) : 0.0;

        switch (profile) {
            case Domain::Replace::SimilarityProfile::Balanced:
                return std::clamp(
                    src_has_name
                        ? (0.45 * s_color + 0.35 * s_struct + 0.12 * s_attr + 0.08 * s_name)
                        : (0.50 * s_color + 0.38 * s_struct + 0.12 * s_attr),
                    0.0, 1.0);
            case Domain::Replace::SimilarityProfile::ColorPalette:
                return std::clamp(
                    src_has_name
                        ? (0.70 * s_color + 0.14 * s_struct + 0.10 * s_attr + 0.06 * s_name)
                        : (0.74 * s_color + 0.16 * s_struct + 0.10 * s_attr),
                    0.0, 1.0);
            case Domain::Replace::SimilarityProfile::ShapeOnly:
                return std::clamp(0.78 * s_struct + 0.14 * s_color + 0.08 * s_attr,
                                  0.0, 1.0);
            case Domain::Replace::SimilarityProfile::ReduxClassic:
                return 0.0;
        }
        return 0.0;
    }

    switch (profile) {
        case Domain::Replace::SimilarityProfile::Balanced: {
            const double prune_dice =
                std::max(0.0, (min_score - 0.25) / 0.75 - 1e-9);
            const double s_dice = computeFullResDice(src, tgt, prune_dice);
            if (s_dice <= 0.0 || s_dice < prune_dice) {
                return 0.0;
            }
            const double s_color = computeColorSimilarity(src, tgt);
            const double s_struct = computeStructuralSimilarity(src, tgt);
            const double s_attr =
                has_meta ? computeSmartAttributeSimilarity(*src_meta, *tgt_meta) : 1.0;
            if (src_has_name) {
                const double s_name = computeSmartNameSimilarity(*src_meta, *tgt_meta);
                return std::clamp(
                    0.75 * s_dice + 0.10 * s_color + 0.05 * s_struct +
                        0.06 * s_attr + 0.04 * s_name,
                    0.0, 1.0);
            }
            return std::clamp(
                0.75 * s_dice + 0.12 * s_color + 0.06 * s_struct + 0.07 * s_attr,
                0.0, 1.0);
        }
        case Domain::Replace::SimilarityProfile::ShapeOnly: {
            const double prune_dice =
                std::max(0.0, (min_score - 0.20) / 0.80 - 1e-9);
            const double s_dice = computeFullResDice(src, tgt, prune_dice);
            if (s_dice <= 0.0 || s_dice < prune_dice) {
                return 0.0;
            }
            const double s_struct = computeStructuralSimilarity(src, tgt);
            const double s_attr =
                has_meta ? computeSmartAttributeSimilarity(*src_meta, *tgt_meta) : 1.0;
            return std::clamp(0.80 * s_dice + 0.14 * s_struct + 0.06 * s_attr,
                              0.0, 1.0);
        }
        case Domain::Replace::SimilarityProfile::ColorPalette: {
            const double dice_w = src_has_name ? 0.25 : 0.26;
            const double non_dice_max = 1.0 - dice_w;
            const double lossless_prune =
                (min_score > non_dice_max)
                    ? ((min_score - non_dice_max) / dice_w - 1e-9)
                    : 0.0;
            const double prune_dice =
                std::max(kColorPaletteTransparentDiceFloor, lossless_prune);
            const double s_dice = computeFullResDice(src, tgt, prune_dice);
            if (s_dice < prune_dice) {
                return 0.0;
            }
            const double s_color = computeColorSimilarity(src, tgt);
            const double s_struct = computeStructuralSimilarity(src, tgt);
            const double s_attr =
                has_meta ? computeSmartAttributeSimilarity(*src_meta, *tgt_meta) : 1.0;
            if (src_has_name) {
                const double s_name = computeSmartNameSimilarity(*src_meta, *tgt_meta);
                return std::clamp(
                    0.55 * s_color + 0.25 * s_dice + 0.06 * s_struct +
                        0.09 * s_attr + 0.05 * s_name,
                    0.0, 1.0);
            }
            return std::clamp(
                0.58 * s_color + 0.26 * s_dice + 0.07 * s_struct + 0.09 * s_attr,
                0.0, 1.0);
        }
        case Domain::Replace::SimilarityProfile::ReduxClassic:
            return 0.0;
    }
    return 0.0;
}

} // namespace

uint64_t computeClientAssetFingerprint(
    const Domain::ItemDefinitionStore* item_store,
    const IO::ISpriteSource* sprite_source) noexcept {
    if (!item_store || !sprite_source) {
        return 0u;
    }
    const uint64_t sprite_fp = sprite_source->getContentFingerprint();
    if (sprite_fp == 0u) {
        return 0u;
    }

    uint64_t fp = kFnvOffsetBasis;
    fnvMixByte(fp, 'T');
    fnvMixByte(fp, 'M');
    fnvMixByte(fp, 'E');
    fnvMixByte(fp, 'F');
    fnvMixByte(fp, 1u);
    fnvMixU64(fp, sprite_fp);

    const uint32_t max_id = std::min<uint32_t>(item_store->getMaxServerId(), 0xFFFFu);
    uint32_t valid_count = 0u;
    for (uint32_t id = 1u; id <= max_id; ++id) {
        const Domain::ItemType* def = item_store->getItemTypeByServerId(id);
        if (!def || def->client_id == 0u) {
            continue;
        }
        ++valid_count;
        fnvMixU32(fp, def->server_id);
        fnvMixU32(fp, def->client_id);
        fnvMixByte(fp, def->width);
        fnvMixByte(fp, def->height);
        fnvMixByte(fp, def->layers);
        fnvMixByte(fp, def->frames);
        fnvMixByte(fp, def->pattern_x);
        fnvMixByte(fp, def->pattern_y);
        fnvMixByte(fp, def->pattern_z);
        fnvMixU32(fp, static_cast<uint32_t>(def->sprite_ids.size()));
        fnvMixU32(fp, def->sprite_ids.empty() ? 0u : def->sprite_ids.front());
        fnvMixU32(fp, def->sprite_ids.empty() ? 0u : def->sprite_ids.back());
        fnvMixU64(fp, static_cast<uint64_t>(def->flags));
        fnvMixByte(fp, def->light_level);
        fnvMixByte(fp, def->has_animation_data ? 1u : 0u);
        fnvMixU16(fp, def->elevation);
    }
    fnvMixU32(fp, valid_count);
    return (fp == 0u) ? 1u : fp;
}

std::optional<Domain::Replace::VisualIndexEntrySnapshot>
extractItemFeatures(const Domain::ItemType& type,
                    IO::ISpriteSource& sprite_source) {
    if (type.server_id == 0u || type.server_id > 0xFFFFu ||
        type.client_id == 0u || type.sprite_ids.empty()) {
        return std::nullopt;
    }

    const auto raster = Utils::rasterizeItemSprite(
        type, sprite_source,
        Utils::ItemRasterizeOptions{
            .frame = 0u,
            .subtype = std::nullopt,
            .crop_empty_cells = false,
            .use_uncached_sprite_reads = true,
        });
    if (!raster || !raster->valid()) {
        return std::nullopt;
    }

    const std::span<const uint8_t> pixels(
        raster->rgba.data(),
        static_cast<size_t>(raster->width) * static_cast<size_t>(raster->height) * 4u);

    Domain::Replace::VisualIndexEntrySnapshot entry;
    entry.item_id = static_cast<uint16_t>(type.server_id);
    entry.width = raster->width;
    entry.height = raster->height;
    entry.is_opaque = isFullyOpaqueRgba(pixels);
    entry.has_light = type.light_level > 0u;
    entry.is_animated = type.frames > 1u && type.has_animation_data;
    entry.draw_height = type.elevation;
    entry.tile_width = static_cast<uint8_t>(
        std::clamp<int>(static_cast<int>(raster->width) / 32, 1, 255));
    entry.tile_height = static_cast<uint8_t>(
        std::clamp<int>(static_cast<int>(raster->height) / 32, 1, 255));
    entry.a_hash = calculateAHashRgba(pixels, raster->width, raster->height);
    entry.d_hash = calculateDHashRgba(pixels, raster->width, raster->height);
    entry.packed_mask = extractPackedMaskRgba(pixels, entry.true_pixels);

    const uint64_t total_pixels =
        static_cast<uint64_t>(raster->width) * static_cast<uint64_t>(raster->height);
    entry.fill_ratio =
        total_pixels > 0u
            ? std::clamp(static_cast<float>(entry.true_pixels) /
                             static_cast<float>(total_pixels),
                         0.0f, 1.0f)
            : 0.0f;
    entry.canonical_mask_32x32 =
        buildCanonicalMask32x32(entry.packed_mask, raster->width, raster->height);

    const auto sig = Services::Visual::SpriteVisualSignature::computeFromRgba(
        raster->width, raster->height, pixels);
    const auto sparse = sig.toSparseTop24();
    entry.oklab_bins = sparse.bins;
    entry.oklab_bin_count = sparse.count;

    return entry;
}

bool isValidVisualEntry(
    const Domain::Replace::VisualIndexEntrySnapshot& entry) noexcept {
    return entry.item_id != 0u && entry.width > 0u && entry.height > 0u &&
           entry.packed_mask.size() == expectedMaskWords(entry.width, entry.height) &&
           entry.oklab_bin_count <= Domain::Replace::kVisualIndexSparseOklabBins;
}

double scoreVisualCandidate(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    Domain::Replace::SimilarityProfile profile,
    double min_score,
    const SmartMetaEntry* src_meta,
    const SmartMetaEntry* tgt_meta) noexcept {
    if (profile == Domain::Replace::SimilarityProfile::ReduxClassic) {
        return scoreReduxClassic(src, tgt, min_score);
    }
    return scoreOklabHybrid(src, tgt, profile, min_score, src_meta, tgt_meta);
}

} // namespace MapEditor::Services::Replace
