#pragma once

#include "Core/Config.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace MapEditor::Core::CreatureHud {

struct Rect {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

struct ColorRgba {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  uint8_t a = 255;

  constexpr bool operator==(const ColorRgba &) const noexcept = default;
};

struct NameBarLayout {
  float anchor_x = 0.0f; // Horizontal center of name (rounded screen px)
  Rect bar_background{}; // 31x4 black border rect (at 1x DPI)
  Rect health_fill{};    // 29x2 #00BC00 fill rect (inset by 1px at 1x DPI)
};

struct TimerLayout {
  float right_x = 0.0f;  // Right edge of timer text (rounded screen px)
  float bottom_y = 0.0f; // Bottom edge of timer text (rounded screen px)
};

// Classic OTClient / REDUX-WX creature HUD palette
inline constexpr ColorRgba kGreen{0x00, 0xBC, 0x00, 0xFF}; // #00BC00
inline constexpr ColorRgba kBlack{0x00, 0x00, 0x00, 0xFF}; // #000000

// Constant screen-space layout metrics (Real Tibia / OTClientV8 / REDUX-WX parity)
inline constexpr float kTileSize = Config::Rendering::TILE_SIZE; // 32.0f
inline constexpr float kMinZoom = 0.10f;                         // 10% zoom
inline constexpr float kBarWidth = 31.0f;
inline constexpr float kBarHeight = 4.0f;
inline constexpr float kHealthInset = 1.0f;
inline constexpr float kHealthWidth = kBarWidth - 2.0f * kHealthInset;  // 29.0f
inline constexpr float kHealthHeight = kBarHeight - 2.0f * kHealthInset; // 2.0f
inline constexpr float kMinNameBarSpacing = 2.0f;
// Baseline distance above the health bar top edge (matches Real Tibia / OTClientV8:
// non-descender outline sits 2px above the bar; descenders y/g/p/q/j clear the bar by 1px).
inline constexpr float kNameBaselineOffsetFromBar = 3.0f;
inline constexpr float kTimerPadding = 2.0f;

// 8-direction 1px outline offsets (constant logical screen px)
inline constexpr std::array<std::array<float, 2>, 8> kOutlineOffsets{{
    {{-1.0f, -1.0f}},
    {{0.0f, -1.0f}},
    {{1.0f, -1.0f}},
    {{-1.0f, 0.0f}},
    {{1.0f, 0.0f}},
    {{-1.0f, 1.0f}},
    {{0.0f, 1.0f}},
    {{1.0f, 1.0f}},
}};

struct CreatureHudVisibility {
  bool show_creatures = false;
  bool show_creature_names = false;
  bool show_creature_timers = false;
  bool show_as_minimap = false;
};

[[nodiscard]] constexpr bool
shouldRenderCreatureHud(const CreatureHudVisibility &vis,
                        float zoom) noexcept {
  return vis.show_creatures &&
         (vis.show_creature_names || vis.show_creature_timers) &&
         !vis.show_as_minimap && zoom >= kMinZoom;
}

[[nodiscard]] inline float sanitizeUiScale(float ui_scale) noexcept {
  return (std::isfinite(ui_scale) && ui_scale > 1.0f) ? ui_scale : 1.0f;
}

// Converts a font bake's ascent into rendered pixel units for font_size
// (identity for TrueType dynamic bakes where baked_size == font_size; scales
// bitmap/fallback fonts such as ProggyClean accurately at HiDPI and custom sizes).
[[nodiscard]] inline float scaleFontAscent(float baked_ascent, float baked_size,
                                           float font_size) noexcept {
  if (!(baked_ascent > 0.0f) || !(baked_size > 0.0f) || !(font_size > 0.0f)) {
    return 0.0f;
  }
  return baked_ascent * (font_size / baked_size);
}

[[nodiscard]] inline NameBarLayout computeCreatureNameBarLayout(
    float tile_screen_x, float tile_screen_y, float zoom, int displacement_x,
    int displacement_y, float elevation_x = 0.0f, float elevation_y = 0.0f,
    float ui_scale = 1.0f) noexcept {
  const float scale = sanitizeUiScale(ui_scale);
  const float bar_w = std::round(kBarWidth * scale);
  const float bar_h = std::round(kBarHeight * scale);
  const float inset = std::max(1.0f, std::round(kHealthInset * scale));
  const float fill_w = std::max(1.0f, bar_w - 2.0f * inset);
  const float fill_h = std::max(1.0f, bar_h - 2.0f * inset);

  const float raw_anchor_x =
      tile_screen_x +
      (kTileSize * 0.5f - static_cast<float>(displacement_x) - elevation_x) *
          zoom;
  const float raw_anchor_y =
      tile_screen_y +
      (-static_cast<float>(displacement_y) - 2.0f - elevation_y) * zoom;

  const float anchor_x = std::round(raw_anchor_x);
  const float bar_x = std::round(raw_anchor_x - bar_w * 0.5f);
  const float bar_y = std::round(raw_anchor_y);

  return NameBarLayout{
      .anchor_x = anchor_x,
      .bar_background = Rect{bar_x, bar_y, bar_w, bar_h},
      .health_fill = Rect{bar_x + inset, bar_y + inset, fill_w, fill_h},
  };
}

// Computes pixel-snapped top-Y for AddText() so the font baseline sits cleanly
// above the health bar matching Real Tibia / OTClientV8 vertical proportions.
[[nodiscard]] inline float computeNameTextTopY(float bar_y, float font_size,
                                               float font_ascent,
                                               float ui_scale = 1.0f) noexcept {
  const float scale = sanitizeUiScale(ui_scale);
  if (font_ascent > 0.0f) {
    const float baseline_gap = std::round(kNameBaselineOffsetFromBar * scale);
    return std::round(bar_y - baseline_gap - font_ascent);
  }
  const float spacing = std::round(kMinNameBarSpacing * scale);
  return std::round(bar_y - spacing - font_size);
}

// Computes pixel-snapped top-Y for AddText() on digit-only spawn timers ("90s"),
// aligning the font baseline directly to bottom_y (which already includes
// kTimerPadding * ui_scale) so the bottom outline sits consistently
// (kTimerPadding * ui_scale - outline_px) inside the tile bottom at all DPIs.
[[nodiscard]] inline float
computeTimerTextTopY(float bottom_y, float font_size,
                     float font_ascent) noexcept {
  if (font_ascent > 0.0f) {
    return std::round(bottom_y - font_ascent);
  }
  return std::round(bottom_y - font_size);
}

[[nodiscard]] inline TimerLayout
computeCreatureTimerLayout(float tile_screen_x, float tile_screen_y,
                           float zoom, float ui_scale = 1.0f) noexcept {
  const float tile_size_px = kTileSize * zoom;
  const float pad = std::round(kTimerPadding * sanitizeUiScale(ui_scale));
  return TimerLayout{
      .right_x = std::round(tile_screen_x + tile_size_px - pad),
      .bottom_y = std::round(tile_screen_y + tile_size_px - pad),
  };
}

[[nodiscard]] constexpr bool
shouldDisplayCreatureTimer(bool is_npc, int32_t spawn_time) noexcept {
  return !is_npc && spawn_time > 0;
}

[[nodiscard]] inline std::string_view
formatSpawnTimerInto(std::span<char> buffer, int32_t spawn_time) noexcept {
  if (spawn_time <= 0 || buffer.size() < 2u) {
    return {};
  }
  const auto [ptr, ec] = std::to_chars(
      buffer.data(), buffer.data() + buffer.size() - 1u, spawn_time);
  if (ec != std::errc{}) {
    return {};
  }
  *ptr = 's';
  const size_t len = static_cast<size_t>((ptr + 1) - buffer.data());
  if (len < buffer.size()) {
    buffer[len] = '\0';
  }
  return std::string_view(buffer.data(), len);
}

} // namespace MapEditor::Core::CreatureHud
