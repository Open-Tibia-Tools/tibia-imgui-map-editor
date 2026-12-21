#pragma once

#include "Core/TileIndicatorTypes.h"
#include "UI/Helpers/PaletteGridModel.h"

#include <cstdint>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Utils {
struct ResolvedBrushPreview;
} // namespace MapEditor::UI::Utils

namespace MapEditor::UI {

inline constexpr float kPaletteSlotIconInset = 2.0f;
inline constexpr float kPaletteSlotLabelHeight = 32.0f;
inline constexpr float kPaletteListRowMinHeight = 36.0f;
inline constexpr float kPaletteListIconSize = 32.0f;

/**
 * Theme-adaptive Tibia-client-style sunken slot palette resolved once per frame.
 * Supports all 16 editor themes via SemanticColors::IsLightTheme().
 */
struct PaletteSlotColors {
  bool isLightTheme = false;
  ImU32 outerShadow = 0;       // 1px top & left outer sunken groove
  ImU32 outerLip = 0;          // 1px right & bottom outer sunken groove
  ImU32 wellNormal = 0;        // recessed slot interior (normal)
  ImU32 wellHover = 0;         // recessed slot interior (hovered)
  ImU32 wellSelected = 0;      // recessed slot interior (selected)
  ImU32 selectionBorder = 0;   // crisp 2px selection accent border
  ImU32 dividerShadow = 0;     // 2px etched divider shadow strip
  ImU32 dividerLip = 0;        // 2px etched divider lip strip
  ImU32 missingSpriteWell = 0; // empty / missing sprite interior fill
  ImU32 decayBadgeBg = 0;      // circular decay badge fill (alpha 220)
  ImU32 decayBadgeFg = 0;      // decay hourglass fill & cap lines
  ImU32 decayBadgeBorder = 0;  // decay circular outline
  ImU32 textPrimary = 0;       // theme-adaptive primary text
  ImU32 textMuted = 0;         // theme-adaptive muted metadata text
};

/**
 * Parameters for rendering a single grid palette slot (icon + optional 2-line label).
 */
struct PaletteGridSlotRenderSpec {
  ImVec2 cellMin{0.0f, 0.0f};
  ImVec2 cellMax{0.0f, 0.0f};
  float iconSize = 32.0f;
  const Utils::ResolvedBrushPreview *preview = nullptr;
  std::string_view label;
  PaletteDogEarCategory dogEarCategory = PaletteDogEarCategory::DefaultRaw;
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  bool showLabels = false;
  bool showDogEar = true;
  bool showDecayBadge = false;
  bool selected = false;
  bool hovered = false;
  float pulseAlpha = 0.0f; // [0..1] animated jump-to-brush green pulse intensity
};

/**
 * Parameters for rendering a single list-view palette row (32x32 slot + label + ID).
 */
struct PaletteListRowRenderSpec {
  ImVec2 rowMin{0.0f, 0.0f};
  ImVec2 rowMax{0.0f, 0.0f};
  const Utils::ResolvedBrushPreview *preview = nullptr;
  std::string_view displayName;
  uint16_t serverId = 0;
  PaletteDogEarCategory dogEarCategory = PaletteDogEarCategory::DefaultRaw;
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  bool showDogEar = true;
  bool showDecayBadge = false;
  bool selected = false;
  bool hovered = false;
  float pulseAlpha = 0.0f; // [0..1] animated jump-to-brush green pulse intensity
};

// Resolves slot colors for the active ImGui theme (call once per frame).
[[nodiscard]] PaletteSlotColors resolvePaletteSlotColors();
[[nodiscard]] PaletteSlotColors resolvePaletteSlotColors(bool isLightTheme);

// Exact 8-category dog-ear corner badge colors (Dark and Light variants).
[[nodiscard]] ImU32 getDogEarColor(PaletteDogEarCategory category,
                                   bool isLightTheme) noexcept;
[[nodiscard]] ImVec4 getDogEarColorVec4(PaletteDogEarCategory category,
                                        bool isLightTheme) noexcept;

// Grid cell & list row sizing metrics.
[[nodiscard]] float paletteGridLabelHeight();
[[nodiscard]] float paletteGridCellWidth(float iconSize) noexcept;
[[nodiscard]] float paletteGridCellHeight(float iconSize, bool showLabels);
[[nodiscard]] float paletteListRowHeight();

// Reusable Tibia-client-style sunken slot drawing primitives (also used by tooltips).
void drawSunkenSlotChrome(ImDrawList *dl, ImVec2 minPos, ImVec2 maxPos,
                          bool selected, bool hovered,
                          const PaletteSlotColors &colors,
                          float dividerY = -1.0f, float pulseAlpha = 0.0f);

void drawSlotSprite(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                    const Utils::ResolvedBrushPreview &preview,
                    const PaletteSlotColors &colors);

void drawDogEarBadge(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                     PaletteDogEarCategory category, bool isLightTheme);

void drawDecayBadge(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                    const PaletteSlotColors &colors);

// Composite slot renderers for Palette Grid & List views.
void renderGridSlot(ImDrawList *dl, const PaletteGridSlotRenderSpec &spec,
                    const PaletteSlotColors &colors);

void renderListRow(ImDrawList *dl, const PaletteListRowRenderSpec &spec,
                   const PaletteSlotColors &colors);

} // namespace MapEditor::UI
