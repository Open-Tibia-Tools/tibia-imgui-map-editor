#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace MapEditor::Services::Visual {

struct SpriteOklabPixel {
    float L = 0.0f;
    float A = 0.0f;
    float B = 0.0f;
    uint8_t opaque = 0u;
    uint8_t contour = 0u;
    uint8_t dark_ink = 0u;
};

struct SpriteDarkInkAnalysis {
    uint32_t opaque_count = 0u;
    uint32_t contour_count = 0u;
    uint32_t dark_ink_count = 0u;
};

inline constexpr uint8_t kSpriteOpaqueAlphaThreshold = 32u;
inline constexpr uint8_t kSpriteTranslucentAlphaThreshold = 2u;

/**
 * Returns the adaptive foreground alpha threshold (`32` for opaque sprites,
 * `2` for purely translucent sprites), or `std::nullopt` when all pixels have
 * alpha <= `2`.
 */
[[nodiscard]] std::optional<uint8_t>
resolveSpriteAlphaThreshold(std::span<const uint8_t> rgba) noexcept;

/**
 * Marks 4-connected `contour` and contrast-gated `dark_ink` flags in-place
 * across a `width x height` `SpriteOklabPixel` buffer whose `opaque` and `L`
 * fields have already been populated.
 */
[[nodiscard]] SpriteDarkInkAnalysis
detectDarkInkContour(std::span<SpriteOklabPixel> pixels,
                     int width,
                     int height) noexcept;

/**
 * Compact quantized Top-24 sparse representation of an OKLab color histogram.
 * Entries are sorted by ascending bin index so Bhattacharyya similarity runs
 * in a single O(count_a + count_b) merge pass with zero heap allocations.
 */
struct SparseOklabHistogram {
    static constexpr size_t kMaxBins = 24;
    static constexpr uint16_t kWeightScale = 65535u;

    std::array<std::pair<uint16_t, uint16_t>, kMaxBins> bins{};
    uint8_t count = 0;

    [[nodiscard]] bool valid() const noexcept { return count > 0; }
    [[nodiscard]] std::span<const std::pair<uint16_t, uint16_t>>
    activeBins() const noexcept {
        return std::span<const std::pair<uint16_t, uint16_t>>(
            bins.data(), std::min<size_t>(count, kMaxBins));
    }

    [[nodiscard]] bool operator==(const SparseOklabHistogram&) const noexcept = default;
};

/**
 * Configuration options for `SpriteVisualSignature::computeFromRgba`.
 * Defaults preserve 100% legacy behavior for `MagicWandVisualMatcher`.
 */
struct VisualSignatureOptions {
    bool strip_dark_outline = false;
    float dark_ramp_end = 0.08f;
    float dark_min_weight = 0.0f;
    float chroma_range = 0.16f;

    [[nodiscard]] bool operator==(const VisualSignatureOptions&) const noexcept = default;
};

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

    void accumulate(const SpriteVisualSignature& other) noexcept;
    bool finalizeAccumulated() noexcept;

    [[nodiscard]] SparseOklabHistogram toSparseTop24() const noexcept;

    [[nodiscard]] static SpriteVisualSignature
    computeFromRgba(uint16_t width, uint16_t height,
                    std::span<const uint8_t> rgba);

    [[nodiscard]] static SpriteVisualSignature
    computeFromRgba(uint16_t width, uint16_t height,
                    std::span<const uint8_t> rgba,
                    const VisualSignatureOptions& opts);

    [[nodiscard]] static SpriteVisualSignature
    pool(std::span<const SpriteVisualSignature* const> signatures);

    [[nodiscard]] static float
    computeSimilarity(const SpriteVisualSignature& a,
                      const SpriteVisualSignature& b) noexcept;

    [[nodiscard]] static float
    computeSparseSimilarity(const SparseOklabHistogram& a,
                            const SparseOklabHistogram& b) noexcept;

    [[nodiscard]] static float
    computeSparseSimilarity(
        std::span<const std::pair<uint16_t, uint16_t>> a,
        std::span<const std::pair<uint16_t, uint16_t>> b) noexcept;
};

} // namespace MapEditor::Services::Visual
