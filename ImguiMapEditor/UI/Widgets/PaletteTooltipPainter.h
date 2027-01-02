#pragma once

#include "Core/UiAnimationMode.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <cstdint>
#include <imgui.h>
#include <optional>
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
  ImU32 textWellBg = 0;
  ImU32 titleText = 0;
  ImU32 subtitleText = 0;
  ImU32 bodyText = 0;
  ImU32 labelText = 0;
  ImU32 valueText = 0;
  ImU32 accentValueText = 0;
  ImU32 actionIdText = 0;
  ImU32 uniqueIdText = 0;
  ImU32 doorIdText = 0;
  ImU32 depotIdText = 0;
  ImU32 readableText = 0;
  ImU32 teleportText = 0;
  ImU32 waypointText = 0;
  ImU32 countText = 0;
  ImU32 tagShadow = 0;
  ImU32 dotNeutral = 0;
  ImU32 dotPositive = 0;
  ImU32 dotWarning = 0;
  ImU32 dotAccent = 0;
  ImU32 highlightRing = 0;
};

struct TooltipPaintContext {
  const Brushes::IBrush *brush = nullptr;
  uint16_t rawItemId = 0;
  Services::SpriteManager *spriteManager = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  UiAnimationMode uiAnimationMode = UiAnimationMode::OnHover;
  int64_t elapsedMs = 0;
  double tooltipShownElapsedMs = 0.0;
  bool isLightTheme = false;
  float dpiScale = 1.0f;
  // Dynamic active highlight (e.g. selected house/zone) without card copy.
  bool highlightActive = false;
  // [0..1] cubic ease-out hover lift progress (draws soft drop shadow &
  // brightened accent border).
  float hoverProgress = 0.0f;
  // Optional bottom screen-space clip Y for tucked accordion deck cards.
  std::optional<float> clipBottomY{};
};

// Resolves exact REDUX-WX Dark or Light tooltip color palette (WCAG AA >= 4.5:1
// for semantic map-card field tones).
[[nodiscard]] TooltipPaintPalette
resolveTooltipPaintPalette(bool isLightTheme) noexcept;

// Resolves semantic field value text color for Dark or Light theme palette.
[[nodiscard]] ImU32
resolveFieldValueColor(Core::Tooltips::TooltipFieldTone tone,
                       const TooltipPaintPalette &palette) noexcept;

// Resolves category border accent color (existing brush categories delegate to
// PaletteSlotRenderer::getDogEarColor; map-card categories use distinct hues).
[[nodiscard]] ImU32
getTooltipAccentColor(Core::Tooltips::TooltipCardAccent accent,
                      bool isLightTheme) noexcept;

// Queries real active Verdana line heights for tooltip roles (Body / Small).
[[nodiscard]] TooltipTextMetrics queryTooltipTextMetricsImGui();

// Measures text width using editor Verdana Typography roles (Body / Small).
[[nodiscard]] float measureTooltipTextImGui(TooltipTextRole role,
                                            std::string_view text);

// Draws a crisp REDUX-WX kitchen-tile technical badge inside [x, y, size, size].
void drawTooltipHeaderBadge(ImDrawList *dl,
                            Core::Tooltips::TooltipHeaderBadge badge, float x,
                            float y, float size);

// Renders a crisp beveled "+N" pill docked at the top-right lip of a collapsed
// deck's front card.
void drawMapCardDeckCountPill(ImDrawList *dl, const ImVec2 &cardOrigin,
                              float cardWidth, uint32_t hiddenCount,
                              float alphaScale, bool isLightTheme,
                              float dpiScale);

// Renders a computed TooltipCardLayout with pixel-exact 3-layer RPG bevel
// chrome, 2px grooved dividers, sunken slots, composites, tags, and decay anim.
void renderTooltipLayout(ImDrawList *dl, const ImVec2 &origin,
                         const Core::Tooltips::TooltipCardData &card,
                         const TooltipCardLayout &layout,
                         const TooltipPaintContext &ctx);

} // namespace MapEditor::UI
