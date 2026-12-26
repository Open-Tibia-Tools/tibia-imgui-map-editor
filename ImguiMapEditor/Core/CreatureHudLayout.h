#pragma once

#include "Core/Config.h"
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
  float anchor_x = 0.0f;      // Horizontal center of name (rounded screen px)
  float name_bottom_y = 0.0f; // Bottom edge of name text (2px above bar top)
  Rect bar_background{};      // 31x4 black border rect
  Rect health_fill{};         // 29x2 #00BC00 fill rect (inset by 1px)
};

struct TimerLayout {
  float right_x = 0.0f;  // Right edge of timer text (rounded screen px)
  float bottom_y = 0.0f; // Bottom edge of timer text (rounded screen px)
};

// Classic OTClient / REDUX-WX creature HUD palette
inline constexpr ColorRgba kGreen{0x00, 0xBC, 0x00, 0xFF}; // #00BC00
inline constexpr ColorRgba kBlack{0x00, 0x00, 0x00, 0xFF}; // #000000

// Constant screen-space layout metrics (REDUX-WX creature_label_layout.h)
inline constexpr float kTileSize = Config::Rendering::TILE_SIZE; // 32.0f
inline constexpr float kMinZoom = 0.10f;                         // 10% zoom
inline constexpr float kBarWidth = 31.0f;
inline constexpr float kBarHeight = 4.0f;
inline constexpr float kHealthInset = 1.0f;
inline constexpr float kHealthWidth = kBarWidth - 2.0f * kHealthInset;  // 29.0f
inline constexpr float kHealthHeight = kBarHeight - 2.0f * kHealthInset; // 2.0f
inline constexpr float kDefaultTextHeight = 12.0f;
inline constexpr float kMinNameBarSpacing = 2.0f;
inline constexpr float kTimerPadding = 2.0f;
inline constexpr uint32_t kDefaultUnknownCreatureOutfit = 128u;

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

[[nodiscard]] constexpr bool shouldRenderCreatureHud(
    bool show_creatures, bool show_creature_names, bool show_creature_timers,
    bool show_as_minimap, float zoom) noexcept {
  return show_creatures && (show_creature_names || show_creature_timers) &&
         !show_as_minimap && zoom >= kMinZoom;
}

[[nodiscard]] inline NameBarLayout computeCreatureNameBarLayout(
    float tile_screen_x, float tile_screen_y, float zoom, int displacement_x,
    int displacement_y, float elevation_x = 0.0f, float elevation_y = 0.0f,
    float measured_glyph_height = 0.0f) noexcept {
  const float raw_anchor_x =
      tile_screen_x +
      (kTileSize * 0.5f - static_cast<float>(displacement_x) - elevation_x) *
          zoom;
  const float raw_anchor_y =
      tile_screen_y +
      (-static_cast<float>(displacement_y) - 2.0f - elevation_y) * zoom;

  const float anchor_x = std::round(raw_anchor_x);
  const float anchor_y = std::round(raw_anchor_y);
  const float bar_x = std::round(raw_anchor_x - kBarWidth * 0.5f);
  float bar_y = anchor_y;

  if (measured_glyph_height > 0.0f) {
    const float text_top = anchor_y - kDefaultTextHeight;
    const float text_bottom = text_top + measured_glyph_height;
    if (bar_y - text_bottom < kMinNameBarSpacing) {
      bar_y = std::round(text_bottom + kMinNameBarSpacing);
    }
  }

  return NameBarLayout{
      .anchor_x = anchor_x,
      .name_bottom_y = bar_y - kMinNameBarSpacing,
      .bar_background = Rect{bar_x, bar_y, kBarWidth, kBarHeight},
      .health_fill = Rect{bar_x + kHealthInset, bar_y + kHealthInset,
                          kHealthWidth, kHealthHeight},
  };
}

[[nodiscard]] inline TimerLayout
computeCreatureTimerLayout(float tile_screen_x, float tile_screen_y,
                           float zoom) noexcept {
  const float tile_size_px = kTileSize * zoom;
  return TimerLayout{
      .right_x = std::round(tile_screen_x + tile_size_px - kTimerPadding),
      .bottom_y = std::round(tile_screen_y + tile_size_px - kTimerPadding),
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
