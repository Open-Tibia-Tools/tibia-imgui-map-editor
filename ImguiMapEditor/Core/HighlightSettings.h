#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace MapEditor::Core {

enum class HighlightMode : uint8_t {
  Classic = 0,
  Modern = 1,
};

enum class HighlightContext : uint8_t {
  CommittedSelection = 0,
  AreaPerimeter,
  HoverTarget,
  MagicWandPreview,
  BucketPreview,
  BucketSwapPreview,
  BrushPreview,
  PasteDragPreview,
  DestructivePreview,
  DestructiveAftermath,
  InvalidPreview,
  SearchTarget,
};

struct HighlightColorPreset {
  const char *name;
  const char *hex;
  std::array<float, 3> rgb;
};

inline constexpr std::array<HighlightColorPreset, 6> kModernHighlightPresets = {{
    {"Search Gold", "#FFC444", {1.0f, 196.0f / 255.0f, 68.0f / 255.0f}},
    {"Electric Cyan", "#38D9FF", {56.0f / 255.0f, 217.0f / 255.0f, 1.0f}},
    {"Emerald Mint", "#2EE68A", {46.0f / 255.0f, 230.0f / 255.0f, 138.0f / 255.0f}},
    {"Royal Violet", "#B37BFF", {179.0f / 255.0f, 123.0f / 255.0f, 1.0f}},
    {"Coral Rose", "#FF6B9E", {1.0f, 107.0f / 255.0f, 158.0f / 255.0f}},
    {"Ice White", "#F2F6FF", {242.0f / 255.0f, 246.0f / 255.0f, 1.0f}},
}};

// kSearchGoldRgb intentionally matches the iconic original Search Results
// yellow #FFC444 (RGB(255, 196, 68)), which is also the user-selected default
// Modern highlight accent color. When a user's Modern accent lies within 32 deg
// OKLCh hue of #FFC444 (including the default), SearchTargetPulseOverlay stays
// visually unmistakable via its 2.0s active locator burst plus 4 fixed dark-
// backed golden corner reticle brackets framing the found target.
inline constexpr std::array<float, 3> kDefaultModernHighlightRgb =
    kModernHighlightPresets[0].rgb;
inline constexpr std::array<float, 3> kSearchGoldRgb =
    kModernHighlightPresets[0].rgb;
inline constexpr std::array<float, 3> kSemanticDangerRgb = {
    1.0f, 74.0f / 255.0f, 74.0f / 255.0f};
inline constexpr std::array<float, 3> kSemanticInvalidRgb = {
    1.0f, 59.0f / 255.0f, 48.0f / 255.0f};
inline constexpr std::array<float, 3> kSemanticAmberRgb = {
    1.0f, 184.0f / 255.0f, 48.0f / 255.0f};

struct HighlightSettings {
  HighlightMode mode = HighlightMode::Modern;
  std::array<float, 3> modern_color = kDefaultModernHighlightRgb;
  bool modern_pulse = true;
  bool modern_preview_translucent = false;

  [[nodiscard]] constexpr bool
  operator==(const HighlightSettings &) const noexcept = default;
};

[[nodiscard]] constexpr std::string_view
highlightModeToString(HighlightMode mode) noexcept {
  switch (mode) {
  case HighlightMode::Classic:
    return "classic";
  case HighlightMode::Modern:
    return "modern";
  }
  return "modern";
}

[[nodiscard]] constexpr HighlightMode
highlightModeFromString(std::string_view value) noexcept {
  if (value == "classic") {
    return HighlightMode::Classic;
  }
  if (value == "modern") {
    return HighlightMode::Modern;
  }
  return HighlightMode::Modern;
}

[[nodiscard]] inline std::array<float, 3>
sanitizeHighlightRgb(const std::array<float, 3> &rgb) noexcept {
  std::array<float, 3> out = kDefaultModernHighlightRgb;
  for (size_t i = 0; i < 3; ++i) {
    if (std::isfinite(rgb[i])) {
      out[i] = std::clamp(rgb[i], 0.0f, 1.0f);
    }
  }
  return out;
}

[[nodiscard]] inline uint8_t highlightFloatToByte(float v) noexcept {
  const float clamped = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
  return static_cast<uint8_t>(std::lround(clamped * 255.0f));
}

[[nodiscard]] inline bool
isHighlightRgbEqual8Bit(const std::array<float, 3> &a,
                        const std::array<float, 3> &b) noexcept {
  return highlightFloatToByte(a[0]) == highlightFloatToByte(b[0]) &&
         highlightFloatToByte(a[1]) == highlightFloatToByte(b[1]) &&
         highlightFloatToByte(a[2]) == highlightFloatToByte(b[2]);
}

[[nodiscard]] inline std::string
formatHighlightHexRgb(const std::array<float, 3> &rgb) {
  const auto clean = sanitizeHighlightRgb(rgb);
  return std::format("#{:02X}{:02X}{:02X}", highlightFloatToByte(clean[0]),
                     highlightFloatToByte(clean[1]),
                     highlightFloatToByte(clean[2]));
}

/**
 * Parses "#RRGGBB" (or "#RRGGBBAA", validating and ignoring trailing alpha).
 * Leaves `out` unmodified and returns false on any malformed input.
 */
[[nodiscard]] inline bool
parseHighlightHexRgb(std::string_view text,
                     std::array<float, 3> &out) noexcept {
  if ((text.size() != 7u && text.size() != 9u) || text[0] != '#') {
    return false;
  }
  const size_t pair_count = (text.size() - 1u) / 2u;
  std::array<float, 3> parsed{};
  for (size_t i = 0; i < pair_count; ++i) {
    unsigned int byte = 0;
    const char *begin = text.data() + 1u + i * 2u;
    const auto res = std::from_chars(begin, begin + 2u, byte, 16);
    if (res.ec != std::errc{} || res.ptr != begin + 2u) {
      return false;
    }
    if (i < 3u) {
      parsed[i] = static_cast<float>(byte) / 255.0f;
    }
  }
  out = parsed;
  return true;
}

} // namespace MapEditor::Core
