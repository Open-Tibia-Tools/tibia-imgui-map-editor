#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace MapEditor::Utils {

struct OklabColor {
  float L = 0.0f;
  float a = 0.0f;
  float b = 0.0f;
};

struct OklchColor {
  float L = 0.0f;
  float C = 0.0f;
  float h = 0.0f; // radians in [-pi, pi]
};

[[nodiscard]] inline float srgbChannelToLinear(float c) noexcept {
  const float clamped = std::isfinite(c) ? std::clamp(c, 0.0f, 1.0f) : 0.0f;
  return (clamped <= 0.04045f)
             ? (clamped / 12.92f)
             : std::pow((clamped + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] inline float linearChannelToSrgb(float c) noexcept {
  const float clamped = std::isfinite(c) ? std::clamp(c, 0.0f, 1.0f) : 0.0f;
  return (clamped <= 0.0031308f)
             ? (12.92f * clamped)
             : (1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f);
}

[[nodiscard]] inline const std::array<float, 256> &
srgbToLinearLut() noexcept {
  static const std::array<float, 256> kTable = []() {
    std::array<float, 256> t{};
    for (size_t i = 0; i < 256u; ++i) {
      t[i] = srgbChannelToLinear(static_cast<float>(i) / 255.0f);
    }
    return t;
  }();
  return kTable;
}

[[nodiscard]] inline OklabColor linearRgbToOklab(float r, float g,
                                                 float b) noexcept {
  const float l = std::cbrtf(0.4122214708f * r + 0.5363325363f * g +
                             0.0514459929f * b);
  const float m = std::cbrtf(0.2119034982f * r + 0.6806995451f * g +
                             0.1073969566f * b);
  const float s = std::cbrtf(0.0883024619f * r + 0.2817188376f * g +
                             0.6299787005f * b);

  return {
      0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
      1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
      0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s,
  };
}

[[nodiscard]] inline OklabColor srgb8ToOklab(uint8_t r8, uint8_t g8,
                                             uint8_t b8) noexcept {
  const auto &lut = srgbToLinearLut();
  return linearRgbToOklab(lut[r8], lut[g8], lut[b8]);
}

[[nodiscard]] inline OklabColor
srgbToOklab(const std::array<float, 3> &rgb) noexcept {
  return linearRgbToOklab(srgbChannelToLinear(rgb[0]),
                          srgbChannelToLinear(rgb[1]),
                          srgbChannelToLinear(rgb[2]));
}

[[nodiscard]] inline std::array<float, 3>
oklabToLinearRgb(OklabColor lab) noexcept {
  const float l_ = lab.L + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
  const float m_ = lab.L - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
  const float s_ = lab.L - 0.0894841775f * lab.a - 1.2914855480f * lab.b;

  const float l = l_ * l_ * l_;
  const float m = m_ * m_ * m_;
  const float s = s_ * s_ * s_;

  return {
      +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
      -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
      -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s,
  };
}

[[nodiscard]] inline OklchColor oklabToOklch(OklabColor lab) noexcept {
  const float c = std::hypot(lab.a, lab.b);
  const float h = (c > 1e-6f) ? std::atan2(lab.b, lab.a) : 0.0f;
  return {lab.L, c, h};
}

[[nodiscard]] inline OklabColor oklchToOklab(OklchColor lch) noexcept {
  return {lch.L, lch.C * std::cos(lch.h), lch.C * std::sin(lch.h)};
}

[[nodiscard]] inline bool
isLinearRgbInGamut(const std::array<float, 3> &lin) noexcept {
  constexpr float kEps = 1e-5f;
  return lin[0] >= -kEps && lin[0] <= 1.0f + kEps && lin[1] >= -kEps &&
         lin[1] <= 1.0f + kEps && lin[2] >= -kEps && lin[2] <= 1.0f + kEps;
}

/**
 * Converts OKLCh to sRGB while strictly preserving lightness L and hue h via
 * chroma bisection when the requested chroma exceeds the sRGB gamut boundary.
 */
[[nodiscard]] inline std::array<float, 3>
oklchToSrgbGamutSafe(OklchColor lch) noexcept {
  const float L = std::isfinite(lch.L) ? std::clamp(lch.L, 0.0f, 1.0f) : 0.0f;
  const float C = std::isfinite(lch.C) ? std::max(0.0f, lch.C) : 0.0f;
  const float h = std::isfinite(lch.h) ? lch.h : 0.0f;
  if (L <= 0.0f) {
    return {0.0f, 0.0f, 0.0f};
  }
  if (L >= 1.0f) {
    return {1.0f, 1.0f, 1.0f};
  }

  const float cos_h = std::cos(h);
  const float sin_h = std::sin(h);
  auto lin = oklabToLinearRgb({L, C * cos_h, C * sin_h});
  if (!isLinearRgbInGamut(lin)) {
    float lo = 0.0f;
    float hi = C;
    for (int iter = 0; iter < 14; ++iter) {
      const float mid = 0.5f * (lo + hi);
      const auto cand = oklabToLinearRgb({L, mid * cos_h, mid * sin_h});
      if (isLinearRgbInGamut(cand)) {
        lo = mid;
        lin = cand;
      } else {
        hi = mid;
      }
    }
    lin = oklabToLinearRgb({L, lo * cos_h, lo * sin_h});
  }

  return {
      linearChannelToSrgb(lin[0]),
      linearChannelToSrgb(lin[1]),
      linearChannelToSrgb(lin[2]),
  };
}

[[nodiscard]] inline float
relativeLuminanceSrgb(const std::array<float, 3> &rgb) noexcept {
  return 0.2126f * srgbChannelToLinear(rgb[0]) +
         0.7152f * srgbChannelToLinear(rgb[1]) +
         0.0722f * srgbChannelToLinear(rgb[2]);
}

[[nodiscard]] inline float
wcagContrastRatio(const std::array<float, 3> &a,
                  const std::array<float, 3> &b) noexcept {
  const float la = relativeLuminanceSrgb(a);
  const float lb = relativeLuminanceSrgb(b);
  const float lighter = std::max(la, lb);
  const float darker = std::min(la, lb);
  return (lighter + 0.05f) / (darker + 0.05f);
}

[[nodiscard]] inline float angularHueDiffDeg(float h1_rad,
                                             float h2_rad) noexcept {
  constexpr float kPi = 3.14159265358979323846f;
  constexpr float kTwoPi = 2.0f * kPi;
  constexpr float kRadToDeg = 180.0f / kPi;
  float diff = std::fmod(std::abs(h1_rad - h2_rad), kTwoPi);
  if (diff > kPi) {
    diff = kTwoPi - diff;
  }
  return diff * kRadToDeg;
}

} // namespace MapEditor::Utils
