#pragma once

#include "Core/HighlightSettings.h"
#include <array>
#include <cstdint>

namespace MapEditor::Utils {

struct RgbaColor {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 0.0f;

  // Packed 0xAABBGGRR (matches Dear ImGui ImU32 layout without including imgui.h).
  [[nodiscard]] uint32_t toAbgr32() const noexcept {
    const uint32_t rb = Core::highlightFloatToByte(r);
    const uint32_t gb = Core::highlightFloatToByte(g);
    const uint32_t bb = Core::highlightFloatToByte(b);
    const uint32_t ab = Core::highlightFloatToByte(a);
    return (ab << 24u) | (bb << 16u) | (gb << 8u) | rb;
  }

  // Packed 0xAARRGGBB (matches cursor badge / zone accent layout).
  [[nodiscard]] uint32_t toArgb32() const noexcept {
    const uint32_t rb = Core::highlightFloatToByte(r);
    const uint32_t gb = Core::highlightFloatToByte(g);
    const uint32_t bb = Core::highlightFloatToByte(b);
    const uint32_t ab = Core::highlightFloatToByte(a);
    return (ab << 24u) | (rb << 16u) | (gb << 8u) | bb;
  }
};

struct DerivedHighlightPalette {
  std::array<float, 3> core_base{};
  std::array<float, 3> core_trough{};
  std::array<float, 3> core_peak{};
  std::array<float, 3> halo_rgb{};
  std::array<float, 3> wash_rgb{};
  std::array<float, 3> hatch_rgb{};
  std::array<float, 3> perimeter_rgb{};
  bool dark_halo = true;
  bool reverse_pulse = false;
  float core_halo_contrast = 1.0f;
};

struct ResolvedHighlightColors {
  RgbaColor outline_core{};
  RgbaColor contrast_halo{};
  RgbaColor wash_fill{};
  RgbaColor hatch_fill{};
  RgbaColor perimeter_core{};
  RgbaColor perimeter_halo{};
  float core_width_px = 1.8f;
  float halo_width_px = 3.0f;
  float hatch_width_px = 1.0f;
  float hatch_period_scale = 1.0f;
  float perimeter_core_width_px = 1.4f;
  float perimeter_halo_width_px = 2.6f;
  float pulse_t = 0.0f;
  bool use_search_distinction = false;
};

inline constexpr float kSearchPulseActiveDurationSec = 2.0f;
inline constexpr float kSearchPulseSettleDurationSec = 0.5f;
inline constexpr float kSearchGoldProximityDeg = 32.0f;

/**
 * Derives contrast-safe outline core, pulse trough/peak, dual-polarity halo
 * (dark ink vs light ivory), wash, hatch, and area-perimeter RGB triplets from
 * a single sRGB base color using OKLab/OKLCh perceptual color math.
 *
 * Guarantees WCAG contrast >= 5.0:1 between core_base and halo_rgb across the
 * entire sRGB cube, preserves exact user RGB whenever already compliant (e.g.
 * #FFC444 Search Gold), and applies reverse-pulse breathing for near-white colors.
 */
[[nodiscard]] DerivedHighlightPalette
deriveHighlightPalette(const std::array<float, 3> &base_rgb) noexcept;

/**
 * Returns true if `rgb` is visually close to Search Gold (#FFC444):
 * OKLCh hue distance < 32 deg, chroma >= 0.04, and lightness >= 0.45.
 */
[[nodiscard]] bool
isNearSearchGold(const std::array<float, 3> &rgb) noexcept;

/**
 * Computes normalized pulse intensity in [0, 1] for the given mode, context,
 * pulse preference, and clock time (`time_sec` is elapsed seconds since target
 * activation for SearchTarget, or global editor time for continuous contexts).
 *
 * Classic mode ignores `modern_pulse` (SearchTarget keeps its 2.0s burst ->
 * 0.5s settle; all other Classic contexts return 0.0f).
 */
[[nodiscard]] float computeHighlightPulseIntensity(
    Core::HighlightMode mode, Core::HighlightContext ctx, bool modern_pulse,
    double time_sec) noexcept;

/**
 * Resolves full RGBA colors, stroke widths, hatch settings, and
 * search-distinction flag for any highlight context. Pure CPU, zero
 * allocations, headless-safe.
 */
[[nodiscard]] ResolvedHighlightColors resolveHighlightColors(
    const Core::HighlightSettings &settings, Core::HighlightContext ctx,
    float zoom, double time_sec, bool is_xray = false) noexcept;

} // namespace MapEditor::Utils
