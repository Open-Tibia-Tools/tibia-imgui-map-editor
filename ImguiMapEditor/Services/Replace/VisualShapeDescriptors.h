#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <array>
#include <cstdint>
#include <span>

namespace MapEditor::Services::Replace {

/**
 * Precomputed query-side canonical 32x32 contour and bit counts so scoring
 * 40k candidates runs purely in integer registers with zero allocations.
 */
struct CanonicalContour32 {
    std::array<uint32_t, 32> mask_rows{};
    std::array<uint32_t, 32> contour_rows{};
    std::array<uint32_t, 32> dilated_contour_rows{};
    uint16_t mask_ones = 0u;
    uint16_t contour_ones = 0u;
    uint16_t tight_ones = 0u;
    float seamless_edge_max = 0.0f;
};

/**
 * Extract Visual V2 shape features from top-down RGBA8:
 *   - Isotropic aspect-preserving `tight_mask_16x16` using box-coverage (>= 25%)
 *   - Tight-bbox bilateral L-R `sym_mcc` and RGBA interior chroma+dL/dy `interior_sym`
 *   - Contrast-gated `dark_outline_ratio` and `seamless_edge_nsew` (protects dark cave/obsidian)
 *   - `bbox_fill`, 2nd-order `elongation`/`orientation_bin`, normalized 32x32 `bbox_*`
 */
void extractTightMaskAndShapeDescriptors(
    std::span<const uint8_t> rgba,
    int width,
    int height,
    std::array<uint64_t, Domain::Replace::kTightMask16Words>& out_tight_16x16,
    Domain::Replace::VisualShapeDescriptors& out_desc) noexcept;

/**
 * Foreground-only tight-bbox 64-bit horizontal difference hash (`dHash`).
 * Averages only opaque pixels per 9x8 cell and fills empty cells from nearest
 * row neighbors so transparent background never injects artificial zero-drops.
 */
[[nodiscard]] uint64_t calculateTightForegroundDHash(
    std::span<const uint8_t> rgba,
    int width,
    int height) noexcept;

/**
 * Precompute 32x32 contour, 3x3 dilated contour, bit counts, and max seamless
 * edge fraction once for a query sprite.
 */
[[nodiscard]] CanonicalContour32 precomputeCanonicalContour(
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& canonical_mask_32x32,
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& tight_mask_16x16,
    const Domain::Replace::VisualShapeDescriptors& shape_desc) noexcept;

/**
 * Maximum seamless edge fraction across N/S/E/W nibbles in [0.0, 1.0].
 */
[[nodiscard]] float maxSeamlessEdgeFraction(uint16_t seamless_edge_nsew) noexcept;

/**
 * Non-negative Matthews Correlation Coefficient (`max(0, phi)`) over 32x32
 * canonical masks (handles full-mask boundary cleanly without division by zero).
 */
[[nodiscard]] double computeCanonicalMcc32(
    const CanonicalContour32& src,
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& tgt_mask) noexcept;

/**
 * Non-negative Matthews Correlation Coefficient (`max(0, phi)`) over isotropic
 * tight-cropped 16x16 masks (4 uint64_t words).
 */
[[nodiscard]] double computeTightMcc16(
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& src_tight,
    uint16_t src_ones,
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& tgt_tight) noexcept;

/**
 * Symmetric 1px-tolerant contour Dice over 32x32 canonical masks, calibrated
 * with `max(0, (raw - 0.15) / 0.85)`. Computed on the fly via 32-bit row bitops.
 */
[[nodiscard]] double computeContourDice32Calibrated(
    const CanonicalContour32& src,
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& tgt_mask) noexcept;

/**
 * Soft multiplicative geometric compatibility in [0.35, 1.0] across
 * `sym_mcc`, `interior_sym`, `dark_outline_ratio`, `seamless_edge_nsew`,
 * `bbox_fill`, `elongation`, and `orientation_bin`.
 */
[[nodiscard]] double computeShapeDescriptorCompatibility(
    const Domain::Replace::VisualShapeDescriptors& src,
    const Domain::Replace::VisualShapeDescriptors& tgt) noexcept;

} // namespace MapEditor::Services::Replace
