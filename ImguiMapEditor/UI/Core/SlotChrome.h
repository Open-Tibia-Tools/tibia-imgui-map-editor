#pragma once

#include "Core/SlotStyle.h"
#include "UI/Core/ImGuiContextData.h"

#include <cstdint>
#include <imgui.h>
#include <optional>

namespace MapEditor::UI {

[[nodiscard]] Core::SlotStyle getActiveSlotStyle() noexcept;
void setActiveSlotStyle(Core::SlotStyle style) noexcept;

/**
 * RAII guard that temporarily overrides the active ImGuiContext's SlotStyle.
 * Safe in headless tests (even without a pre-attached ImGuiContextData) and
 * refuses to clobber foreign ImGuiIO::UserData pointers.
 */
class ScopedSlotStyle {
public:
  explicit ScopedSlotStyle(Core::SlotStyle style) noexcept;
  ~ScopedSlotStyle() noexcept;

  ScopedSlotStyle(const ScopedSlotStyle &) = delete;
  ScopedSlotStyle &operator=(const ScopedSlotStyle &) = delete;
  ScopedSlotStyle(ScopedSlotStyle &&) = delete;
  ScopedSlotStyle &operator=(ScopedSlotStyle &&) = delete;

private:
  enum class RestoreMode : uint8_t { None, RestoreValue, DetachLocal };

  ImGuiContextData local_ctx_{};
  Core::SlotStyle prev_style_ = Core::SlotStyle::Rounded;
  RestoreMode mode_ = RestoreMode::None;
};

/**
 * Theme-adaptive chrome palette resolved once per frame/loop so large grids
 * incur zero per-slot ImGuiStyle or ImGuiIO lookups.
 */
struct SlotChromeColors {
  Core::SlotStyle style = Core::SlotStyle::Rounded;
  bool isLightTheme = false;

  // Classic Tibia-client 1px sunken bevel palette
  ImU32 outerShadow = 0;       // 1px top & left outer sunken groove
  ImU32 outerLip = 0;          // 1px right & bottom outer sunken groove
  ImU32 wellNormal = 0;        // recessed slot interior (normal)
  ImU32 wellHover = 0;         // recessed slot interior (hovered)
  ImU32 wellSelected = 0;      // recessed slot interior (selected)
  ImU32 selectionBorder = 0;   // crisp 2px selection accent border
  ImU32 dividerShadow = 0;     // 2px etched divider shadow strip
  ImU32 dividerLip = 0;        // 2px etched divider lip strip
  ImU32 missingSpriteWell = 0; // empty / missing sprite interior fill

  // Modern rounded slot palette (matching ItemPropertySections Rotate tiles)
  ImU32 roundedNormalBg = 0;
  ImU32 roundedHoverBg = 0;
  ImU32 roundedPressedBg = 0;
  ImU32 roundedSelectedBg = 0;
  ImU32 roundedEmptyBg = 0;
  ImU32 roundedBorderNormal = 0;
  ImU32 roundedBorderHover = 0;
  ImU32 roundedBorderSelected = 0;
  ImU32 roundedDivider = 0;
};

struct SlotChromeOptions {
  bool selected = false;
  bool hovered = false;
  bool disabled = false;
  bool accent_outline = false;
  float rounding = 3.0f;
  float alpha_scale = 1.0f;
  bool pressed = false;
  bool empty = false;
  float divider_y = -1.0f;
  float pulse_alpha = 0.0f;
  ImU32 accent_border = 0;
  float accent_thickness = 1.0f;
  std::optional<Core::SlotStyle> style_override = std::nullopt;
};

struct ResolvedSlotChrome {
  Core::SlotStyle style = Core::SlotStyle::Rounded;
  ImU32 fill_color = 0;
  ImU32 border_color = 0;
  float border_thickness = 0.0f;
  float rounding = 0.0f;
  float alpha = 0.0f;
  bool visible = false;
  bool draw_sunken_bevel = false;
  bool draw_accent_frame = false;
};

[[nodiscard]] SlotChromeColors resolveSlotChromeColors();
[[nodiscard]] SlotChromeColors resolveSlotChromeColors(bool isLightTheme);

[[nodiscard]] ResolvedSlotChrome
resolveSlotChromeVisuals(const SlotChromeOptions &opts,
                         const SlotChromeColors &colors) noexcept;

[[nodiscard]] float activeSlotRounding(
    float rounded_radius = 3.0f,
    std::optional<Core::SlotStyle> style_override = std::nullopt) noexcept;

void drawPixelSnappedFrame(ImDrawList *dl, float x0, float y0, float x1,
                           float y1, float thickness, ImU32 color);

void drawContainedStroke(ImDrawList *dl, float x0, float y0, float x1, float y1,
                         ImU32 color, float rounding, float thickness);

void drawSpriteSlotChrome(ImDrawList *dl, ImVec2 min, ImVec2 max,
                          const SlotChromeOptions &opts = {},
                          const SlotChromeColors *pre_resolved = nullptr);

void drawSlotDividerVertical(
    ImDrawList *dl, float x, float y0, float y1, const SlotChromeColors &colors,
    std::optional<Core::SlotStyle> style_override = std::nullopt,
    float alpha_scale = 1.0f);

} // namespace MapEditor::UI
