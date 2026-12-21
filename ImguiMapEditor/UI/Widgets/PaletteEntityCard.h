#pragma once

#include "Core/TileIndicatorTypes.h"
#include "UI/Widgets/PaletteSlotRenderer.h"

#include <cstdint>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor::UI {

inline constexpr float kPaletteEntityCardMinHeight = 44.0f;

struct PaletteEntityCardSpec {
  ImVec2 minPos{0.0f, 0.0f};
  ImVec2 maxPos{0.0f, 0.0f};
  std::string_view indexText;
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  std::optional<ImU32> swatchColor{};
  bool useCustomBadge = false;
  uint8_t customR = 0;
  uint8_t customG = 0;
  uint8_t customB = 0;
  std::string_view customFullLabel;
  std::string_view customShortLabel;
  std::string_view title;
  std::string_view subtitle;
  ImU32 subtitleColor = 0;
  std::string_view subtitleSecond;
  ImU32 subtitleSecondColor = 0;
  std::string_view rightBadge;
  bool rightBadgeAccent = false;
  bool showChevron = false;
  bool expanded = false;
  float indentPx = 0.0f;
  bool selected = false;
  bool hovered = false;
};

struct PaletteEntityChevronRect {
  ImVec2 minPos{0.0f, 0.0f};
  ImVec2 maxPos{0.0f, 0.0f};
};

[[nodiscard]] float paletteEntityCardHeight();

[[nodiscard]] PaletteEntityChevronRect
paletteEntityCardChevronRect(ImVec2 cardMin, ImVec2 cardMax,
                             float indentPx = 0.0f) noexcept;

// Renders a compact Redux-style 44px sunken entity card for House, Waypoint,
// Zone, and Town palettes with dark/light theme support.
void drawPaletteEntityCard(ImDrawList *dl, const PaletteEntityCardSpec &spec,
                           const PaletteSlotColors &colors);

} // namespace MapEditor::UI
