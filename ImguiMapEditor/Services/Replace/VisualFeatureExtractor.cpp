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

using Domain::Replace::ItemArchetype;
using Domain::Replace::OklabMatchMode;
using Domain::Replace::OklabTuningParams;
using Domain::Replace::SimilarityProfile;
using Domain::Replace::VisualIndexEntrySnapshot;

constexpr uint8_t kAlphaOpaqueThreshold = 10u;
constexpr size_t kStackMaskWords = 256u; // Up to 128x128 sprites with zero heap allocation
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr float kFullOpaqueFillThreshold = 0.98f;
constexpr double kNameBonusWeight = 0.04;

struct ResizedMaskBuffer {
    std::array<uint64_t, kStackMaskWords> stack{};
    std::vector<uint64_t> heap;
    size_t word_count = 0u;

    [[nodiscard]] std::span<uint64_t> allocate(size_t words) {
        word_count = words;
        if (words <= kStackMaskWords) {
            std::fill_n(stack.data(), words, uint64_t{0});
            return {stack.data(), words};
        }
        heap.assign(words, uint64_t{0});
        return {heap.data(), words};
    }

    [[nodiscard]] std::span<const uint64_t> view() const noexcept {
        return word_count <= kStackMaskWords
                   ? std::span<const uint64_t>(stack.data(), word_count)
                   : std::span<const uint64_t>(heap.data(), word_count);
    }
};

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

// Preserved 100% verbatim for RME ReduxClassic opaque matching parity.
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
    std::span<const uint64_t> a,
    std::span<const uint64_t> b) noexcept {
    const size_t words = std::min(a.size(), b.size());
    uint64_t count = 0u;
    for (size_t i = 0u; i < words; ++i) {
        count += static_cast<uint64_t>(std::popcount(a[i] & b[i]));
    }
    return count;
}

[[nodiscard]] bool resizePackedMaskInto(std::span<const uint64_t> src,
                                        int src_w,
                                        int src_h,
                                        int dst_w,
                                        int dst_h,
                                        ResizedMaskBuffer& out,
                                        uint64_t& out_ones) {
    out_ones = 0u;
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return false;
    }
    const size_t src_pixels = static_cast<size_t>(src_w) * static_cast<size_t>(src_h);
    if (src.size() * 64u < src_pixels) {
        return false;
    }
    const size_t dst_pixels = static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h);
    const std::span<uint64_t> dst = out.allocate((dst_pixels + 63u) / 64u);

    uint64_t ones = 0u;
    for (int y = 0; y < dst_h; ++y) {
        const int sy = std::clamp((y * src_h) / dst_h, 0, src_h - 1);
        const size_t src_row = static_cast<size_t>(sy) * static_cast<size_t>(src_w);
        const size_t dst_row = static_cast<size_t>(y) * static_cast<size_t>(dst_w);
        for (int x = 0; x < dst_w; ++x) {
            const int sx = std::clamp((x * src_w) / dst_w, 0, src_w - 1);
            const size_t src_idx = src_row + static_cast<size_t>(sx);
            if (((src[src_idx >> 6u] >> (src_idx & 63u)) & uint64_t{1}) != 0u) {
                const size_t dst_idx = dst_row + static_cast<size_t>(x);
                dst[dst_idx >> 6u] |= (uint64_t{1} << (dst_idx & 63u));
                ++ones;
            }
        }
    }
    out_ones = ones;
    return true;
}

// Preserved verbatim for RME ReduxClassic transparent matching parity (including Q7 resize).
[[nodiscard]] double computeFullResDice(const VisualIndexEntrySnapshot& src,
                                        const VisualIndexEntrySnapshot& tgt,
                                        double min_dice) noexcept {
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

    if (src.true_pixels == 0u || tgt.true_pixels == 0u) {
        return 0.0;
    }

    const int dst_w = static_cast<int>(std::max(src.width, tgt.width));
    const int dst_h = static_cast<int>(std::max(src.height, tgt.height));
    const bool resize_src = (src.width != dst_w || src.height != dst_h);
    const bool resize_tgt = (tgt.width != dst_w || tgt.height != dst_h);

    ResizedMaskBuffer resized_src;
    ResizedMaskBuffer resized_tgt;
    uint64_t src_ones = src.true_pixels;
    uint64_t tgt_ones = tgt.true_pixels;
    if (resize_src) {
        if (!resizePackedMaskInto(src.packed_mask, src.width, src.height, dst_w, dst_h,
                                  resized_src, src_ones)) {
            return 0.0;
        }
    }
    if (resize_tgt) {
        if (!resizePackedMaskInto(tgt.packed_mask, tgt.width, tgt.height, dst_w, dst_h,
                                  resized_tgt, tgt_ones)) {
            return 0.0;
        }
    }

    const std::span<const uint64_t> m1 =
        resize_src ? resized_src.view() : std::span<const uint64_t>(src.packed_mask);
    const std::span<const uint64_t> m2 =
        resize_tgt ? resized_tgt.view() : std::span<const uint64_t>(tgt.packed_mask);
    if (m1.empty() || m2.empty() || m1.size() != m2.size()) {
        return 0.0;
    }
    const uint64_t total_ones = src_ones + tgt_ones;
    if (total_ones == 0u) {
        return 0.0;
    }
    if (min_dice > 0.0 &&
        (2.0 * static_cast<double>(std::min(src_ones, tgt_ones))) /
                static_cast<double>(total_ones) <
            min_dice) {
        return 0.0;
    }
    const uint64_t tp = intersectionCount(m1, m2);
    return tp > 0u
               ? (2.0 * static_cast<double>(tp)) / static_cast<double>(total_ones)
               : 0.0;
}

[[nodiscard]] double computeColorSimilarity(
    const VisualIndexEntrySnapshot& src,
    const VisualIndexEntrySnapshot& tgt) noexcept {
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

[[nodiscard]] inline double calibratedHamming64(uint64_t a, uint64_t b) noexcept {
    const double raw = 1.0 - (static_cast<double>(std::popcount(a ^ b)) / 64.0);
    return std::max(0.0, 2.0 * raw - 1.0);
}

[[nodiscard]] double scoreReduxClassic(const VisualIndexEntrySnapshot& src,
                                       const VisualIndexEntrySnapshot& tgt,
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

[[nodiscard]] double defaultArchetypeColorWeight(bool is_full_opaque) noexcept {
    // True 2-pass default: solid opaque tiles (>= 98% fill) share a 32x32 square
    // silhouette so Stage 1 blends texture structure (45%) + OKLab color (55%).
    // All transparent sprites (including hollow FullGround cutouts like #475) use
    // 0% Stage-1 color so Pass 1 isolates pure Shape x Class matches cleanly.
    return is_full_opaque ? 0.55 : 0.0;
}

[[nodiscard]] double adaptiveCanvasWeight(ItemArchetype src_arch,
                                          float src_seam_max,
                                          float tgt_seam_max) noexcept {
    if (src_arch == ItemArchetype::FullGround ||
        src_arch == ItemArchetype::BorderCarpet ||
        src_arch == ItemArchetype::WallArchitecture ||
        src_seam_max >= 0.50f || tgt_seam_max >= 0.50f) {
        return 1.00;
    }
    if (src_arch == ItemArchetype::WorldProp ||
        src_arch == ItemArchetype::WorldContainer ||
        src_arch == ItemArchetype::WallHangable) {
        return 0.70;
    }
    return 0.40;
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

std::optional<VisualIndexEntrySnapshot>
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

    VisualIndexEntrySnapshot entry;
    entry.item_id = static_cast<uint16_t>(type.server_id);
    entry.width = raster->width;
    entry.height = raster->height;
    entry.is_opaque = isFullyOpaqueRgba(pixels);
    entry.has_light = type.light_level > 0u;
    entry.is_animated = type.frames > 1u || type.animate_always;
    entry.draw_height = type.elevation;
    entry.tile_width = static_cast<uint8_t>(
        std::clamp<int>(static_cast<int>(raster->width) / 32, 1, 255));
    entry.tile_height = static_cast<uint8_t>(
        std::clamp<int>(static_cast<int>(raster->height) / 32, 1, 255));
    entry.a_hash = calculateAHashRgba(pixels, raster->width, raster->height);
    entry.d_hash = calculateTightForegroundDHash(pixels, raster->width, raster->height);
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

    extractTightMaskAndShapeDescriptors(
        pixels, raster->width, raster->height,
        entry.tight_mask_16x16, entry.shape_desc);

    // Outline-stripped OKLab for transparent sprites; preserve dark cave floors on opaque tiles.
    const Services::Visual::VisualSignatureOptions sig_opts{
        .strip_dark_outline = !entry.is_opaque,
        .dark_ramp_end = 0.22f,
        .dark_min_weight = 0.10f,
        .chroma_range = 0.24f,
    };
    const auto sig = Services::Visual::SpriteVisualSignature::computeFromRgba(
        raster->width, raster->height, pixels, sig_opts);
    const auto sparse = sig.toSparseTop24();
    entry.oklab_bins = sparse.bins;
    entry.oklab_bin_count = sparse.count;

    return entry;
}

bool isValidVisualEntry(const VisualIndexEntrySnapshot& entry) noexcept {
    return entry.item_id != 0u && entry.width > 0u && entry.height > 0u &&
           entry.packed_mask.size() == expectedMaskWords(entry.width, entry.height) &&
           entry.oklab_bin_count <= Domain::Replace::kVisualIndexSparseOklabBins;
}

PreparedVisualQuery prepareOklabQuery(
    const VisualIndexEntrySnapshot& src,
    const SmartMetaEntry* src_meta,
    const OklabTuningParams& tuning) noexcept {
    PreparedVisualQuery q;
    q.src_entry = &src;
    q.src_meta = (src_meta && src_meta->valid) ? src_meta : nullptr;
    q.src_contour = precomputeCanonicalContour(
        src.canonical_mask_32x32, src.tight_mask_16x16, src.shape_desc);
    q.src_is_full_opaque =
        src.is_opaque || src.fill_ratio >= kFullOpaqueFillThreshold;
    q.src_archetype =
        q.src_meta ? q.src_meta->archetype
                   : (q.src_is_full_opaque ? ItemArchetype::FullGround
                                           : ItemArchetype::WorldProp);
    q.pure_visual = (tuning.match_mode == OklabMatchMode::PureVisual);
    q.effective_affinity_strength =
        q.pure_visual
            ? 0.0
            : (std::isfinite(tuning.class_affinity_strength)
                   ? std::clamp<double>(tuning.class_affinity_strength, 0.0, 1.5)
                   : 1.0);
    q.name_weight =
        (!q.pure_visual && q.src_meta && q.src_meta->name_token_count > 0u)
            ? kNameBonusWeight
            : 0.0;

    double base_color_w = defaultArchetypeColorWeight(q.src_is_full_opaque);
    if (tuning.match_mode == OklabMatchMode::Shape) {
        base_color_w = 0.0;
    } else if (tuning.match_mode == OklabMatchMode::ColorPalette) {
        base_color_w = q.src_is_full_opaque ? 0.82 : 0.78;
    }

    const double bias =
        std::isfinite(tuning.color_shape_bias)
            ? std::clamp<double>(tuning.color_shape_bias, -1.0, 1.0)
            : 0.0;
    double w_color = base_color_w;
    if (bias > 0.0) {
        w_color = base_color_w + bias * (1.0 - base_color_w);
    } else if (bias < 0.0) {
        w_color = base_color_w * (1.0 + bias);
    }
    q.w_color = std::clamp(w_color, 0.0, 1.0);
    q.w_shape = 1.0 - q.w_color;
    return q;
}

VisualCandidateScore scoreOklabCandidate(
    const PreparedVisualQuery& prepared,
    const VisualIndexEntrySnapshot& tgt,
    const SmartMetaEntry* tgt_meta,
    double min_score) noexcept {
    VisualCandidateScore out;
    if (!prepared.src_entry) {
        return out;
    }
    const VisualIndexEntrySnapshot& src = *prepared.src_entry;
    const bool tgt_is_full_opaque =
        tgt.is_opaque || tgt.fill_ratio >= kFullOpaqueFillThreshold;
    const bool has_meta =
        prepared.src_meta != nullptr && tgt_meta != nullptr && tgt_meta->valid;

    out.tgt_archetype =
        has_meta ? tgt_meta->archetype
                 : (tgt_is_full_opaque ? ItemArchetype::FullGround
                                       : ItemArchetype::WorldProp);

    double m_domain = 1.0;
    if (has_meta) {
        m_domain = computeSoftDomainAffinity(
            *prepared.src_meta, *tgt_meta,
            src.tile_width, src.tile_height, tgt.tile_width, tgt.tile_height,
            prepared.effective_affinity_strength);
        out.class_tier = computeClassTier(*prepared.src_meta, *tgt_meta);
    } else {
        out.class_tier = (prepared.src_archetype == out.tgt_archetype) ? 0u : 3u;
    }

    // Soft full-opaque vs sparse-transparent compatibility (never a hard 0 cliff).
    // Always applies when either side is FullGround so solid floors never crush
    // hollow ground cutouts (e.g. #475 stair rims), even in ColorPalette mode.
    const bool involves_ground =
        prepared.src_archetype == ItemArchetype::FullGround ||
        out.tgt_archetype == ItemArchetype::FullGround;
    if (!prepared.pure_visual && prepared.effective_affinity_strength > 1e-6 &&
        (prepared.src_is_full_opaque != tgt_is_full_opaque) &&
        (prepared.w_color < 0.70 || involves_ground)) {
        const double fill_gap = std::abs(static_cast<double>(src.fill_ratio) -
                                         static_cast<double>(tgt.fill_ratio));
        const double op_m = std::clamp(1.0 - 0.85 * fill_gap, 0.35, 1.0);
        m_domain = std::clamp(
            m_domain * std::pow(op_m, prepared.effective_affinity_strength),
            0.15, 1.0);
    }
    out.m_domain = m_domain;

    // Early O(1) upper-bound prune before visual computation.
    if (min_score > 0.0 && (m_domain + prepared.name_weight) < min_score - 1e-9) {
        return out;
    }

    double s_shape = 0.0;
    if (prepared.src_is_full_opaque && tgt_is_full_opaque) {
        const double s_ahash = calibratedHamming64(src.a_hash, tgt.a_hash);
        const double s_dhash = calibratedHamming64(src.d_hash, tgt.d_hash);
        const double mcc32 =
            computeCanonicalMcc32(prepared.src_contour, tgt.canonical_mask_32x32);
        s_shape = std::clamp(0.45 * s_ahash + 0.35 * s_dhash + 0.20 * mcc32,
                             0.0, 1.0);
    } else {
        const double gate_desc =
            computeShapeDescriptorCompatibility(src.shape_desc, tgt.shape_desc);
        const double mcc32 =
            computeCanonicalMcc32(prepared.src_contour, tgt.canonical_mask_32x32);
        const float tgt_seam_max =
            maxSeamlessEdgeFraction(tgt.shape_desc.seamless_edge_nsew);
        const double w_canvas = adaptiveCanvasWeight(
            prepared.src_archetype, prepared.src_contour.seamless_edge_max,
            tgt_seam_max);
        const double t16_mcc =
            (w_canvas < 0.999)
                ? computeTightMcc16(src.tight_mask_16x16,
                                    prepared.src_contour.tight_ones,
                                    tgt.tight_mask_16x16)
                : 0.0;
        const double s_dhash = calibratedHamming64(src.d_hash, tgt.d_hash);

        // Stage-A prune before on-the-fly Con32_1px and sparse OKLab merge.
        if (min_score > 0.0) {
            const double s_canvas_ub = 0.50 * mcc32 + 0.50;
            const double s_shape_ub =
                (0.85 * (w_canvas * s_canvas_ub + (1.0 - w_canvas) * t16_mcc) +
                 0.15 * s_dhash) * gate_desc;
            const double s_vis_ub =
                prepared.w_shape * std::min(1.0, s_shape_ub) + prepared.w_color;
            if ((s_vis_ub * m_domain + prepared.name_weight) < min_score - 1e-9) {
                return out;
            }
        }

        const double con32_cal = computeContourDice32Calibrated(
            prepared.src_contour, tgt.canonical_mask_32x32);
        const double s_canvas = 0.50 * mcc32 + 0.50 * con32_cal;
        const double s_geo = w_canvas * s_canvas + (1.0 - w_canvas) * t16_mcc;
        s_shape = std::clamp((0.85 * s_geo + 0.15 * s_dhash) * gate_desc,
                             0.0, 1.0);
    }

    if (min_score > 0.0 &&
        ((prepared.w_shape * s_shape + prepared.w_color) * m_domain +
         prepared.name_weight) < min_score - 1e-9) {
        return out;
    }

    const double s_color = computeColorSimilarity(src, tgt);
    const double s_visual =
        std::clamp(prepared.w_shape * s_shape + prepared.w_color * s_color,
                   0.0, 1.0);
    const double s_name =
        has_meta ? computeSmartNameSimilarity(*prepared.src_meta, *tgt_meta) : 0.0;
    const double s_stage1 =
        std::clamp(s_visual * m_domain + prepared.name_weight * s_name,
                   0.0, 1.0);

    out.s_shape = s_shape;
    out.s_color = s_color;
    out.s_visual = s_visual;
    out.s_name = s_name;
    out.s_stage1 = s_stage1;
    return out;
}

double scoreVisualCandidate(const VisualIndexEntrySnapshot& src,
                            const VisualIndexEntrySnapshot& tgt,
                            SimilarityProfile profile,
                            double min_score,
                            const SmartMetaEntry* src_meta,
                            const SmartMetaEntry* tgt_meta,
                            const OklabTuningParams& tuning) noexcept {
    if (profile == SimilarityProfile::ReduxClassic) {
        return scoreReduxClassic(src, tgt, min_score);
    }
    OklabTuningParams effective = tuning;
    if (profile != SimilarityProfile::Balanced &&
        effective.match_mode == OklabMatchMode::Auto) {
        effective.match_mode =
            Domain::Replace::makeDefaultOklabTuningParams(profile).match_mode;
    }
    const PreparedVisualQuery prepared = prepareOklabQuery(src, src_meta, effective);
    return scoreOklabCandidate(prepared, tgt, tgt_meta, min_score).s_stage1;
}

} // namespace MapEditor::Services::Replace
