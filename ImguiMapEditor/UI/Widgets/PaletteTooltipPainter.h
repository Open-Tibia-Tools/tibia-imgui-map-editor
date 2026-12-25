#pragma once

#include "Core/UiAnimationMode.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <cstdint>
#include <imgui.h>
#include <string_view>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

inline constexpr double kTooltipDecayAnimIntervalMs = 800.0;

struct TooltipPaintPalette {
  ImU32 windowOutline = 0;
  ImU32 windowBg = 0;
  ImU32 windowBevelDark = 0;
  ImU32 windowBevelLight = 0;
  ImU32 slotBg = 0;
  ImU32 slotBevelDark = 0;
  ImU32 slotBevelLight = 0;
  ImU32 dividerDark = 0;
  ImU32 dividerLight = 0;
  ImU32 titleText = 0;
  ImU32 subtitleText = 0;
  ImU32 bodyText = 0;
  ImU32 labelText = 0;
  ImU32 valueText = 0;
  ImU32 accentValueText = 0;
  ImU32 countText = 0;
  ImU32 tagShadow = 0;
  ImU32 dotNeutral = 0;
  ImU32 dotPositive = 0;
  ImU32 dotWarning = 0;
  ImU32 dotAccent = 0;
};

struct TooltipPaintContext {
  const Brushes::IBrush *brush = nullptr;
  uint16_t rawItemId = 0;
  Services::SpriteManager *spriteManager = nullptr;
  Services::ClientDataService *clientData = nullptr;
  UiAnimationMode uiAnimationMode = UiAnimationMode::OnHover;
  int64_t elapsedMs = 0;
  double tooltipShownElapsedMs = 0.0;
  bool isLightTheme = false;
  float dpiScale = 1.0f;
};

// Resolves exact REDUX-WX Dark or Light tooltip color palette.
[[nodiscard]] TooltipPaintPalette
resolveTooltipPaintPalette(bool isLightTheme) noexcept;

// Resolves exact 8-category accent border color (shared with PaletteSlotRenderer).
[[nodiscard]] ImU32 getTooltipAccentColor(TooltipCardAccent accent,
                                          bool isLightTheme) noexcept;

// Queries real active Verdana line heights scaled gently with tooltip tileSize.
[[nodiscard]] TooltipTextMetrics queryTooltipTextMetricsImGui(float tileSize = 32.0f);

// Measures text width using dynamic Verdana font sizing scaled with tooltip tileSize.
[[nodiscard]] float measureTooltipTextImGui(TooltipTextRole role,
                                            std::string_view text,
                                            float tileSize = 32.0f);

// Draws a crisp REDUX-WX kitchen-tile technical badge inside [x, y, size, size].
void drawTooltipHeaderBadge(ImDrawList *dl, TooltipHeaderBadge badge, float x,
                            float y, float size, float fontSize = 0.0f);

// Renders a computed TooltipCardLayout with pixel-exact 3-layer RPG bevel
// chrome, 2px grooved dividers, sunken slots, composites, tags, and decay anim.
void renderTooltipLayout(ImDrawList *dl, const ImVec2 &origin,
                         const TooltipCardData &card,
                         const TooltipCardLayout &layout,
                         const TooltipPaintContext &ctx);

} // namespace MapEditor::UI
