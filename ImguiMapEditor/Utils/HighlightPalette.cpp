#include "Utils/HighlightPalette.h"

#include "Utils/OklabColor.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Utils {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kHalfPi = 1.57079632679489661923f;
constexpr float kTargetCoreHaloContrast = 5.25f;
constexpr float kNearWhiteLThreshold = 0.90f;

constexpr std::array<float, 3> kDarkInkBaseRgb = {
    10.0f / 255.0f, 12.0f / 255.0f, 16.0f / 255.0f};
constexpr std::array<float, 3> kLightIvoryBaseRgb = {
    244.0f / 255.0f, 246.0f / 255.0f, 250.0f / 255.0f};

[[nodiscard]] std::array<float, 3>
lerpRgb(const std::array<float, 3> &a, const std::array<float, 3> &b,
        float t) noexcept {
  const float u = std::clamp(t, 0.0f, 1.0f);
  return {
      a[0] + (b[0] - a[0]) * u,
      a[1] + (b[1] - a[1]) * u,
      a[2] + (b[2] - a[2]) * u,
  };
}

[[nodiscard]] RgbaColor makeRgba(const std::array<float, 3> &rgb,
                                 float alpha) noexcept {
  return {
      std::clamp(rgb[0], 0.0f, 1.0f),
      std::clamp(rgb[1], 0.0f, 1.0f),
      std::clamp(rgb[2], 0.0f, 1.0f),
      std::clamp(alpha, 0.0f, 1.0f),
  };
}

[[nodiscard]] float computeSearchBurstIntensity(double elapsed_sec) noexcept {
  if (!(elapsed_sec >= 0.0)) {
    return 1.0f;
  }
  constexpr double kAngularSpeed = 5.5;
  const double settle_end =
      static_cast<double>(kSearchPulseActiveDurationSec) +
      static_cast<double>(kSearchPulseSettleDurationSec);
  if (elapsed_sec >= settle_end) {
    return 0.0f;
  }
  const float wave = static_cast<float>(
      0.5 + 0.5 * std::sin(elapsed_sec * kAngularSpeed +
                           static_cast<double>(kHalfPi)));
  if (elapsed_sec <= static_cast<double>(kSearchPulseActiveDurationSec)) {
    return wave;
  }
  const double fade_u =
      (elapsed_sec - static_cast<double>(kSearchPulseActiveDurationSec)) /
      static_cast<double>(kSearchPulseSettleDurationSec);
  const float envelope = static_cast<float>(
      0.5 * (1.0 + std::cos(static_cast<double>(kPi) * fade_u)));
  return wave * envelope;
}

[[nodiscard]] float computeSmoothWave(double time_sec, double omega) noexcept {
  if (!std::isfinite(time_sec)) {
    return 0.0f;
  }
  return static_cast<float>(0.5 + 0.5 * std::sin(time_sec * omega));
}

[[nodiscard]] ResolvedHighlightColors
resolveClassicStyle(Core::HighlightContext ctx, float zoom, double time_sec,
                    bool is_xray) noexcept {
  const float z = (std::isfinite(zoom) && zoom > 0.0f) ? zoom : 1.0f;
  ResolvedHighlightColors out{};
  out.hatch_width_px = std::clamp(z * 1.0f, 1.0f, 2.5f);
  out.perimeter_core_width_px = std::clamp(1.2f + z * 0.35f, 1.2f, 2.0f);
  out.perimeter_halo_width_px = std::clamp(2.2f + z * 0.6f, 2.2f, 3.2f);

  switch (ctx) {
  case Core::HighlightContext::SearchTarget: {
    const float p = computeSearchBurstIntensity(time_sec);
    out.pulse_t = p;
    out.halo_width_px = std::clamp(2.4f + z * 1.4f, 2.4f, 4.4f) + 1.4f * p;
    out.core_width_px = std::clamp(1.2f + z * 0.7f, 1.3f, 2.4f) + 0.8f * p;
    out.contrast_halo =
        makeRgba(kDarkInkBaseRgb, (195.0f + 45.0f * p) / 255.0f);
    out.outline_core = {
        1.0f,
        (196.0f + 48.0f * p) / 255.0f,
        (68.0f + 88.0f * p) / 255.0f,
        (232.0f + 23.0f * p) / 255.0f,
    };
    const float wash_a =
        is_xray ? (36.0f + 46.0f * p) : (12.0f + 40.0f * p);
    out.wash_fill = {1.0f, 212.0f / 255.0f, 64.0f / 255.0f, wash_a / 255.0f};
    if (is_xray) {
      out.hatch_fill = {1.0f, 200.0f / 255.0f, 64.0f / 255.0f,
                        (72.0f + 48.0f * p) / 255.0f};
    }
    return out;
  }
  case Core::HighlightContext::HoverTarget:
    out.core_width_px = 1.0f;
    out.halo_width_px = 2.0f;
    out.outline_core = {1.0f, 1.0f, 1.0f, 160.0f / 255.0f};
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 120.0f / 255.0f};
    return out;
  case Core::HighlightContext::MagicWandPreview: {
    constexpr std::array<float, 3> kClassicCyan = {
        115.0f / 255.0f, 235.0f / 255.0f, 1.0f};
    out.halo_width_px = std::clamp(1.2f + z * 1.8f, 1.8f, 4.5f);
    out.core_width_px = std::clamp(0.75f + z * 0.85f, 1.0f, 2.5f);
    out.outline_core = makeRgba(kClassicCyan, 235.0f / 255.0f);
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 170.0f / 255.0f};
    out.wash_fill = makeRgba(kClassicCyan, 0.15f);
    return out;
  }
  case Core::HighlightContext::BucketPreview: {
    constexpr std::array<float, 3> kClassicTeal = {
        74.0f / 255.0f, 232.0f / 255.0f, 216.0f / 255.0f};
    out.halo_width_px = std::clamp(1.2f + z * 1.8f, 1.8f, 4.5f);
    out.core_width_px = std::clamp(0.75f + z * 0.85f, 1.0f, 2.5f);
    out.outline_core = makeRgba(kClassicTeal, 245.0f / 255.0f);
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 178.0f / 255.0f};
    out.hatch_fill = makeRgba(kClassicTeal, 0.25f);
    return out;
  }
  case Core::HighlightContext::BucketSwapPreview: {
    constexpr std::array<float, 3> kClassicSwap = {
        1.0f, 200.0f / 255.0f, 87.0f / 255.0f};
    out.halo_width_px = std::clamp(1.2f + z * 1.8f, 1.8f, 4.5f);
    out.core_width_px = std::clamp(0.75f + z * 0.85f, 1.0f, 2.5f);
    out.outline_core = makeRgba(kClassicSwap, 245.0f / 255.0f);
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 178.0f / 255.0f};
    out.hatch_fill = makeRgba(kClassicSwap, 0.25f);
    return out;
  }
  case Core::HighlightContext::DestructivePreview:
  case Core::HighlightContext::DestructiveAftermath: {
    constexpr std::array<float, 3> kClassicErase = {
        1.0f, 110.0f / 255.0f, 110.0f / 255.0f};
    out.halo_width_px = std::clamp(1.2f + z * 1.8f, 1.8f, 4.5f);
    out.core_width_px = std::clamp(0.75f + z * 0.85f, 1.0f, 2.5f);
    out.outline_core = makeRgba(kClassicErase, 245.0f / 255.0f);
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 178.0f / 255.0f};
    out.hatch_fill = makeRgba(kClassicErase, 0.25f);
    return out;
  }
  case Core::HighlightContext::InvalidPreview:
    out.halo_width_px = std::clamp(1.2f + z * 1.8f, 1.8f, 4.5f);
    out.core_width_px = std::clamp(0.75f + z * 0.85f, 1.0f, 2.5f);
    out.outline_core = {1.0f, 64.0f / 255.0f, 64.0f / 255.0f, 220.0f / 255.0f};
    out.contrast_halo = {0.0f, 0.0f, 0.0f, 180.0f / 255.0f};
    out.wash_fill = {1.0f, 48.0f / 255.0f, 48.0f / 255.0f, 0.25f};
    return out;
  case Core::HighlightContext::CommittedSelection:
  case Core::HighlightContext::AreaPerimeter:
  case Core::HighlightContext::BrushPreview:
  case Core::HighlightContext::PasteDragPreview:
    break;
  }
  return out;
}

[[nodiscard]] std::array<float, 3>
selectModernBaseRgb(const Core::HighlightSettings &settings,
                    Core::HighlightContext ctx) noexcept {
  switch (ctx) {
  case Core::HighlightContext::BucketSwapPreview:
    return Core::kSemanticAmberRgb;
  case Core::HighlightContext::DestructivePreview:
  case Core::HighlightContext::DestructiveAftermath:
    return Core::kSemanticDangerRgb;
  case Core::HighlightContext::InvalidPreview:
    return Core::kSemanticInvalidRgb;
  case Core::HighlightContext::SearchTarget:
    return Core::kSearchGoldRgb;
  case Core::HighlightContext::CommittedSelection:
  case Core::HighlightContext::AreaPerimeter:
  case Core::HighlightContext::HoverTarget:
  case Core::HighlightContext::MagicWandPreview:
  case Core::HighlightContext::BucketPreview:
  case Core::HighlightContext::BrushPreview:
  case Core::HighlightContext::PasteDragPreview:
    return Core::sanitizeHighlightRgb(settings.modern_color);
  }
  return Core::sanitizeHighlightRgb(settings.modern_color);
}

} // namespace

DerivedHighlightPalette
deriveHighlightPalette(const std::array<float, 3> &base_rgb) noexcept {
  const auto clean = Core::sanitizeHighlightRgb(base_rgb);
  const OklchColor user_lch = oklabToOklch(srgbToOklab(clean));

  // Build subtle hue-harmonized dark ink and light ivory halo candidates.
  const auto dark_tint = oklchToSrgbGamutSafe(
      {0.145f, std::min(user_lch.C * 0.08f, 0.012f), user_lch.h});
  const auto dark_halo_rgb = lerpRgb(kDarkInkBaseRgb, dark_tint, 0.25f);

  const auto light_tint = oklchToSrgbGamutSafe(
      {0.955f, std::min(user_lch.C * 0.06f, 0.012f), user_lch.h});
  const auto light_halo_rgb = lerpRgb(kLightIvoryBaseRgb, light_tint, 0.25f);

  const float dark_contrast = wcagContrastRatio(clean, dark_halo_rgb);
  const float light_contrast = wcagContrastRatio(clean, light_halo_rgb);
  const bool use_dark_halo = (dark_contrast >= light_contrast);

  DerivedHighlightPalette pal{};
  pal.dark_halo = use_dark_halo;
  pal.halo_rgb = use_dark_halo ? dark_halo_rgb : light_halo_rgb;
  pal.core_base = clean;

  // Enforce >= 5.25:1 WCAG contrast (preserving >= 5.0:1 after 8-bit rounding)
  // while leaving already-compliant colors untouched verbatim.
  if (wcagContrastRatio(pal.core_base, pal.halo_rgb) < kTargetCoreHaloContrast) {
    if (use_dark_halo) {
      float lo = user_lch.L;
      float hi = 0.96f;
      for (int iter = 0; iter < 14; ++iter) {
        const float mid = 0.5f * (lo + hi);
        const auto cand = oklchToSrgbGamutSafe({mid, user_lch.C, user_lch.h});
        if (wcagContrastRatio(cand, pal.halo_rgb) >= kTargetCoreHaloContrast) {
          hi = mid;
        } else {
          lo = mid;
        }
      }
      pal.core_base = oklchToSrgbGamutSafe({hi, user_lch.C, user_lch.h});
    } else {
      float lo = 0.04f;
      float hi = user_lch.L;
      for (int iter = 0; iter < 14; ++iter) {
        const float mid = 0.5f * (lo + hi);
        const auto cand = oklchToSrgbGamutSafe({mid, user_lch.C, user_lch.h});
        if (wcagContrastRatio(cand, pal.halo_rgb) >= kTargetCoreHaloContrast) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      pal.core_base = oklchToSrgbGamutSafe({lo, user_lch.C, user_lch.h});
    }
  }

  const OklchColor core_lch = oklabToOklch(srgbToOklab(pal.core_base));
  pal.core_halo_contrast = wcagContrastRatio(pal.core_base, pal.halo_rgb);

  // Derive pulse trough/peak with edge-safe near-white reverse breathing.
  if (use_dark_halo) {
    if (core_lch.L >= kNearWhiteLThreshold) {
      pal.reverse_pulse = true;
      pal.core_peak = pal.core_base;
      pal.core_trough = oklchToSrgbGamutSafe(
          {std::max(0.76f, core_lch.L - 0.11f), core_lch.C, core_lch.h});
    } else {
      pal.reverse_pulse = false;
      pal.core_trough = pal.core_base;
      // Physical incandescent exposure lift in linear RGB: brightens toward
      // luminous highlight naturally without chroma-crushing saturated colors
      // (maps #FFC444 Search Gold -> ~#FFF698, matching SearchTargetPulseOverlay).
      const std::array<float, 3> lin = {
          srgbChannelToLinear(pal.core_base[0]),
          srgbChannelToLinear(pal.core_base[1]),
          srgbChannelToLinear(pal.core_base[2]),
      };
      pal.core_peak = {
          linearChannelToSrgb(std::min(1.0f, lin[0] * 1.24f + 0.24f)),
          linearChannelToSrgb(std::min(1.0f, lin[1] * 1.24f + 0.24f)),
          linearChannelToSrgb(std::min(1.0f, lin[2] * 1.24f + 0.24f)),
      };
    }
  } else {
    pal.reverse_pulse = false;
    pal.core_trough = pal.core_base;
    const float peak_l = (core_lch.L >= 0.14f)
                             ? std::max(0.05f, core_lch.L - 0.08f)
                             : (core_lch.L + 0.12f);
    pal.core_peak = oklchToSrgbGamutSafe({peak_l, core_lch.C, core_lch.h});
  }

  // Wash & hatch preserve full saturation for luminous colors and lift dark
  // user choices into a readable tinted veil rather than a muddy shadow.
  if (use_dark_halo) {
    pal.wash_rgb = (core_lch.L >= 0.68f)
                       ? pal.core_base
                       : oklchToSrgbGamutSafe(
                             {std::min(0.74f, core_lch.L + 0.06f), core_lch.C,
                              core_lch.h});
    pal.hatch_rgb = pal.core_base;
  } else {
    pal.wash_rgb = oklchToSrgbGamutSafe(
        {std::clamp(core_lch.L + 0.26f, 0.45f, 0.72f),
         std::min(core_lch.C * 1.05f, 0.22f), core_lch.h});
    pal.hatch_rgb = oklchToSrgbGamutSafe(
        {std::clamp(core_lch.L + 0.18f, 0.36f, 0.65f), core_lch.C, core_lch.h});
  }

  // Outer area perimeter stays vivid and subtly harmonized with the core.
  const float perim_l = use_dark_halo
                            ? std::clamp(core_lch.L, 0.62f, 0.92f)
                            : std::max(0.16f, core_lch.L - 0.03f);
  pal.perimeter_rgb =
      (use_dark_halo && core_lch.L >= 0.68f)
          ? pal.core_base
          : oklchToSrgbGamutSafe({perim_l, core_lch.C * 0.94f, core_lch.h});

  return pal;
}

bool isNearSearchGold(const std::array<float, 3> &rgb) noexcept {
  const OklchColor lch = oklabToOklch(srgbToOklab(Core::sanitizeHighlightRgb(rgb)));
  if (lch.C < 0.04f || lch.L < 0.45f) {
    return false;
  }
  const OklchColor gold_lch = oklabToOklch(srgbToOklab(Core::kSearchGoldRgb));
  return angularHueDiffDeg(lch.h, gold_lch.h) < kSearchGoldProximityDeg;
}

float computeHighlightPulseIntensity(Core::HighlightMode mode,
                                     Core::HighlightContext ctx,
                                     bool modern_pulse,
                                     double time_sec) noexcept {
  if (mode == Core::HighlightMode::Classic) {
    return (ctx == Core::HighlightContext::SearchTarget)
               ? computeSearchBurstIntensity(time_sec)
               : 0.0f;
  }
  if (!modern_pulse) {
    return 0.0f;
  }
  switch (ctx) {
  case Core::HighlightContext::CommittedSelection:
  case Core::HighlightContext::AreaPerimeter:
    return computeSmoothWave(time_sec, 2.6);
  case Core::HighlightContext::HoverTarget:
  case Core::HighlightContext::InvalidPreview:
    return 0.0f;
  case Core::HighlightContext::MagicWandPreview:
  case Core::HighlightContext::BucketPreview:
  case Core::HighlightContext::BucketSwapPreview:
    return computeSmoothWave(time_sec, 2.8);
  case Core::HighlightContext::BrushPreview:
  case Core::HighlightContext::PasteDragPreview:
    return computeSmoothWave(time_sec, 3.0);
  case Core::HighlightContext::DestructivePreview:
  case Core::HighlightContext::DestructiveAftermath:
    return computeSmoothWave(time_sec, 3.6);
  case Core::HighlightContext::SearchTarget:
    return computeSearchBurstIntensity(time_sec);
  }
  return 0.0f;
}

ResolvedHighlightColors
resolveHighlightColors(const Core::HighlightSettings &settings,
                       Core::HighlightContext ctx, float zoom, double time_sec,
                       bool is_xray) noexcept {
  if (settings.mode == Core::HighlightMode::Classic) {
    return resolveClassicStyle(ctx, zoom, time_sec, is_xray);
  }

  const float z = (std::isfinite(zoom) && zoom > 0.0f) ? zoom : 1.0f;
  const auto base_rgb = selectModernBaseRgb(settings, ctx);
  const DerivedHighlightPalette pal = deriveHighlightPalette(base_rgb);

  const bool pulse_active =
      settings.modern_pulse && ctx != Core::HighlightContext::HoverTarget &&
      ctx != Core::HighlightContext::InvalidPreview;
  const float p = computeHighlightPulseIntensity(settings.mode, ctx,
                                                 settings.modern_pulse, time_sec);

  const auto core_rgb = pulse_active ? lerpRgb(pal.core_trough, pal.core_peak, p)
                                     : pal.core_base;

  ResolvedHighlightColors out{};
  out.pulse_t = p;
  out.hatch_width_px = std::clamp(z * 1.0f, 1.0f, 2.5f);
  out.perimeter_core_width_px = std::clamp(1.2f + z * 0.35f, 1.2f, 2.0f);
  out.perimeter_halo_width_px = std::clamp(2.2f + z * 0.6f, 2.2f, 3.2f);

  const float base_halo_w = std::clamp(2.4f + z * 1.4f, 2.4f, 4.4f);
  const float base_core_w = std::clamp(1.2f + z * 0.7f, 1.3f, 2.4f);
  const float base_halo_a = pal.dark_halo ? (195.0f / 255.0f) : 0.85f;

  // Populate perimeter colors for every Modern context so area/footprint
  // overlays can draw solid bounds directly from the same resolved struct.
  out.perimeter_core = makeRgba(pal.perimeter_rgb, 0.82f + 0.10f * p);
  out.perimeter_halo = makeRgba(pal.halo_rgb, 0.72f + 0.12f * p);

  switch (ctx) {
  case Core::HighlightContext::CommittedSelection:
  case Core::HighlightContext::AreaPerimeter:
    out.halo_width_px = base_halo_w + 0.75f * p;
    out.core_width_px = base_core_w + 0.45f * p;
    out.outline_core = makeRgba(core_rgb, 0.91f + 0.09f * p);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, std::min(0.96f, base_halo_a + 0.16f * p));
    out.wash_fill = makeRgba(pal.wash_rgb,
                             is_xray ? (0.14f + 0.16f * p)
                                     : (0.05f + 0.09f * p));
    if (is_xray) {
      out.hatch_fill = makeRgba(pal.hatch_rgb, 0.28f + 0.16f * p);
    }
    break;

  case Core::HighlightContext::HoverTarget:
    out.halo_width_px = base_halo_w * 0.80f;
    out.core_width_px = base_core_w * 0.80f;
    out.outline_core = makeRgba(pal.core_base, 0.84f);
    out.contrast_halo = makeRgba(pal.halo_rgb, 0.70f);
    out.wash_fill = makeRgba(pal.wash_rgb, is_xray ? 0.12f : 0.02f);
    if (is_xray) {
      out.hatch_fill = makeRgba(pal.hatch_rgb, 0.24f);
    }
    break;

  case Core::HighlightContext::MagicWandPreview:
  case Core::HighlightContext::BucketPreview:
  case Core::HighlightContext::BucketSwapPreview:
    out.halo_width_px = base_halo_w * 0.90f + 0.45f * p;
    out.core_width_px = base_core_w * 0.90f + 0.25f * p;
    out.outline_core = makeRgba(core_rgb, 0.90f + 0.08f * p);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, std::min(0.92f, base_halo_a + 0.12f * p));
    out.wash_fill = makeRgba(pal.wash_rgb,
                             is_xray ? 0.14f : (0.04f + 0.05f * p));
    out.hatch_fill = makeRgba(pal.hatch_rgb, 0.22f + 0.08f * p);
    break;

  case Core::HighlightContext::BrushPreview:
  case Core::HighlightContext::PasteDragPreview:
    out.halo_width_px = std::clamp(2.2f + z * 1.2f, 2.2f, 3.8f) + 0.45f * p;
    out.core_width_px = std::clamp(1.1f + z * 0.65f, 1.2f, 2.1f) + 0.25f * p;
    out.outline_core = makeRgba(core_rgb, 0.88f + 0.10f * p);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, std::min(0.92f, base_halo_a + 0.14f * p));
    out.wash_fill = makeRgba(pal.wash_rgb, 0.04f + 0.06f * p);
    break;

  case Core::HighlightContext::DestructivePreview:
    out.halo_width_px = base_halo_w + 0.65f * p;
    out.core_width_px = base_core_w + 0.40f * p;
    out.outline_core = makeRgba(core_rgb, 0.92f + 0.08f * p);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, std::min(0.95f, base_halo_a + 0.14f * p));
    break;

  case Core::HighlightContext::DestructiveAftermath:
    out.halo_width_px = base_halo_w + 0.55f * p;
    out.core_width_px = base_core_w + 0.35f * p;
    out.outline_core = makeRgba(core_rgb, 0.92f + 0.08f * p);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, std::min(0.95f, base_halo_a + 0.14f * p));
    break;

  case Core::HighlightContext::InvalidPreview:
    out.halo_width_px = base_halo_w;
    out.core_width_px = base_core_w;
    out.outline_core = makeRgba(pal.core_base, 0.95f);
    out.contrast_halo = makeRgba(pal.halo_rgb, 0.84f);
    out.wash_fill = makeRgba(pal.wash_rgb, 0.22f);
    out.hatch_fill = makeRgba(pal.hatch_rgb, 0.24f);
    break;

  case Core::HighlightContext::SearchTarget:
    out.halo_width_px = base_halo_w + 1.4f * p;
    out.core_width_px = base_core_w + 0.8f * p;
    out.outline_core = makeRgba(core_rgb, (232.0f + 23.0f * p) / 255.0f);
    out.contrast_halo =
        makeRgba(pal.halo_rgb, (195.0f + 45.0f * p) / 255.0f);
    out.wash_fill = makeRgba(pal.wash_rgb,
                             is_xray ? ((36.0f + 46.0f * p) / 255.0f)
                                     : ((12.0f + 40.0f * p) / 255.0f));
    if (is_xray) {
      out.hatch_fill =
          makeRgba(pal.hatch_rgb, (72.0f + 48.0f * p) / 255.0f);
    }
    out.use_search_distinction = isNearSearchGold(settings.modern_color);
    break;
  }

  return out;
}

} // namespace MapEditor::Utils
