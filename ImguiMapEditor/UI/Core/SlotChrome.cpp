#include "UI/Core/SlotChrome.h"

#include "UI/Core/Theme.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

[[nodiscard]] ImU32 scaleColorAlpha(ImU32 col, float scale) noexcept {
  const float clamped = std::clamp(scale, 0.0f, 1.0f);
  if (clamped >= 0.999f) {
    return col;
  }
  const uint32_t alpha = (col >> IM_COL32_A_SHIFT) & 0xFFu;
  const uint32_t scaled = static_cast<uint32_t>(
      std::clamp(static_cast<int>(std::lround(static_cast<float>(alpha) * clamped)),
                 0, 255));
  return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (scaled << IM_COL32_A_SHIFT);
}

void drawPixelSnappedFrame(ImDrawList *dl, float x0, float y0, float x1,
                           float y1, float thickness, ImU32 color) {
  const float t = std::max(1.0f, std::round(thickness));
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + t), color, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y1 - t), ImVec2(x1, y1), color, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y0 + t), ImVec2(x0 + t, y1 - t), color, 0.0f);
  dl->AddRectFilled(ImVec2(x1 - t, y0 + t), ImVec2(x1, y1 - t), color, 0.0f);
}

[[nodiscard]] ImU32 computePulseBorderColor(bool isLightTheme,
                                            float pulseAlpha) noexcept {
  const float t = std::clamp(pulseAlpha, 0.0f, 1.0f);
  if (isLightTheme) {
    return IM_COL32(static_cast<int>(std::round(24.0f + 16.0f * t)),
                    static_cast<int>(std::round(135.0f + 60.0f * t)),
                    static_cast<int>(std::round(50.0f + 25.0f * t)), 255);
  }
  return IM_COL32(static_cast<int>(std::round(35.0f * (1.0f - t) + 55.0f * t)),
                  static_cast<int>(std::round(160.0f + 95.0f * t)),
                  static_cast<int>(std::round(65.0f + 45.0f * t)), 255);
}

void drawSunkenChromeImpl(ImDrawList *dl, float x0, float y0, float x1,
                          float y1, const SlotChromeOptions &opts,
                          const SlotChromeColors &c, float alpha) {
  const bool active_state =
      !opts.disabled && (opts.selected || opts.pressed || opts.hovered);
  const bool dim_at_rest = opts.disabled || (opts.empty && !active_state);
  const ImU32 wellBg =
      opts.disabled   ? c.wellNormal
      : opts.selected ? c.wellSelected
      : opts.pressed  ? c.wellSelected
      : opts.hovered  ? c.wellHover
                      : c.wellNormal;
  const float fillAlpha = dim_at_rest ? alpha * 0.70f : alpha;
  dl->AddRectFilled(ImVec2(x0 + 1.0f, y0 + 1.0f), ImVec2(x1 - 1.0f, y1 - 1.0f),
                    scaleColorAlpha(wellBg, fillAlpha), 0.0f);

  // Pixel-snapped 1px Tibia-client outer sunken groove (top/left shadow, bottom/right lip).
  const ImU32 shadow = scaleColorAlpha(c.outerShadow, alpha);
  const ImU32 lip = scaleColorAlpha(c.outerLip, alpha);
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + 1.0f), shadow, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y0 + 1.0f), ImVec2(x0 + 1.0f, y1), shadow, 0.0f);
  dl->AddRectFilled(ImVec2(x0 + 1.0f, y1 - 1.0f), ImVec2(x1, y1), lip, 0.0f);
  dl->AddRectFilled(ImVec2(x1 - 1.0f, y0 + 1.0f), ImVec2(x1, y1 - 1.0f), lip, 0.0f);

  if (opts.divider_y > y0 + 2.0f && opts.divider_y < y1 - 2.0f) {
    const float dy = std::floor(opts.divider_y);
    dl->AddRectFilled(ImVec2(x0 + 1.0f, dy - 1.0f), ImVec2(x1 - 1.0f, dy),
                      scaleColorAlpha(c.dividerShadow, alpha), 0.0f);
    dl->AddRectFilled(ImVec2(x0 + 1.0f, dy), ImVec2(x1 - 1.0f, dy + 1.0f),
                      scaleColorAlpha(c.dividerLip, alpha), 0.0f);
  }

  if (opts.pulse_alpha > 0.001f) {
    drawPixelSnappedFrame(
        dl, x0, y0, x1, y1, 2.0f,
        scaleColorAlpha(computePulseBorderColor(c.isLightTheme, opts.pulse_alpha),
                        alpha));
  } else if (opts.selected) {
    drawPixelSnappedFrame(dl, x0, y0, x1, y1, 2.0f,
                          scaleColorAlpha(c.selectionBorder, alpha));
  } else if (opts.accent_border != 0u) {
    drawPixelSnappedFrame(dl, x0, y0, x1, y1,
                          std::max(1.0f, opts.accent_thickness),
                          scaleColorAlpha(opts.accent_border, alpha));
  } else if (opts.accent_outline) {
    drawPixelSnappedFrame(dl, x0, y0, x1, y1,
                          std::max(1.0f, opts.accent_thickness),
                          scaleColorAlpha(c.selectionBorder, alpha));
  }
}

void drawRoundedChromeImpl(ImDrawList *dl, float x0, float y0, float x1,
                           float y1, const SlotChromeOptions &opts,
                           const SlotChromeColors &c, float alpha) {
  const float maxR = std::floor(std::min(x1 - x0, y1 - y0) * 0.5f);
  const float r = std::clamp(std::round(opts.rounding), 0.0f, maxR);

  const ImU32 fillBg =
      opts.disabled   ? c.roundedEmptyBg
      : opts.selected ? c.roundedSelectedBg
      : opts.pressed  ? c.roundedPressedBg
      : opts.hovered  ? c.roundedHoverBg
      : opts.empty    ? c.roundedEmptyBg
                      : c.roundedNormalBg;
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                    scaleColorAlpha(fillBg, alpha), r);

  if (opts.divider_y > y0 + 2.0f && opts.divider_y < y1 - 2.0f) {
    const float dy = std::floor(opts.divider_y);
    dl->AddLineH(x0 + 2.0f, x1 - 2.0f, dy,
                 scaleColorAlpha(c.roundedDivider, alpha), 1.0f);
  }

  ImU32 borderCol = c.roundedBorderNormal;
  float thickness = 1.0f;
  if (opts.pulse_alpha > 0.001f) {
    borderCol = computePulseBorderColor(c.isLightTheme, opts.pulse_alpha);
    thickness = 2.0f;
  } else if (opts.selected) {
    borderCol = c.roundedBorderSelected;
    thickness = 2.0f;
  } else if (opts.accent_border != 0u) {
    borderCol = opts.accent_border;
    thickness = std::max(1.0f, std::round(opts.accent_thickness));
  } else if (opts.accent_outline) {
    borderCol = c.roundedBorderSelected;
    thickness = std::max(1.0f, std::round(opts.accent_thickness));
  } else if (opts.hovered && !opts.disabled) {
    borderCol = c.roundedBorderHover;
    thickness = 1.0f;
  }

  // Keep strokes strictly inside [x0,y0]..[x1,y1] with zero layout shift or bleed.
  // Integer coordinates, rounding, and thickness hit ImGui 1.93's baked corner path.
  if ((dl->Flags & ImDrawFlags_StrokeLegacy) != 0) {
    const float inset = std::max(0.0f, (thickness - 1.0f) * 0.5f);
    const float strokeR = std::max(0.0f, r - inset);
    dl->AddRect(ImVec2(x0 + inset, y0 + inset), ImVec2(x1 - inset, y1 - inset),
                scaleColorAlpha(borderCol, alpha), strokeR, thickness);
  } else {
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1),
                scaleColorAlpha(borderCol, alpha), r, thickness,
                ImDrawFlags_StrokeInside);
  }
}

} // namespace

void attachUiStyleContext(UiStyleContext *ctx) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  ImGui::GetIO().UserData = ctx;
}

void detachUiStyleContext(UiStyleContext *ctx) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();
  if (ctx == nullptr || io.UserData == ctx) {
    io.UserData = nullptr;
  }
}

Core::SlotStyle getActiveSlotStyle() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return Core::SlotStyle::Rounded;
  }
  const auto *ctx = static_cast<const UiStyleContext *>(ImGui::GetIO().UserData);
  return ctx ? ctx->slot_style : Core::SlotStyle::Rounded;
}

void setActiveSlotStyle(Core::SlotStyle style) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  if (auto *ctx = static_cast<UiStyleContext *>(ImGui::GetIO().UserData)) {
    ctx->slot_style = style;
  }
}

ScopedSlotStyle::ScopedSlotStyle(Core::SlotStyle style) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  ImGuiIO &io = ImGui::GetIO();
  prev_user_data_ = io.UserData;
  if (const auto *existing = static_cast<const UiStyleContext *>(prev_user_data_)) {
    local_ctx_ = *existing;
  }
  local_ctx_.slot_style = style;
  io.UserData = &local_ctx_;
  active_ = true;
}

ScopedSlotStyle::~ScopedSlotStyle() noexcept {
  if (active_ && ImGui::GetCurrentContext() != nullptr) {
    ImGui::GetIO().UserData = prev_user_data_;
  }
}

SlotChromeColors resolveSlotChromeColors() {
  return resolveSlotChromeColors(SC::IsLightTheme());
}

SlotChromeColors resolveSlotChromeColors(bool isLightTheme) {
  SlotChromeColors c;
  c.style = getActiveSlotStyle();
  c.isLightTheme = isLightTheme;
  c.selectionBorder = IM_COL32(0, 120, 215, 255); // #0078D7

  if (isLightTheme) {
    c.outerShadow = IM_COL32(180, 184, 192, 255);   // #B4B8C0
    c.outerLip = IM_COL32(255, 255, 255, 255);      // #FFFFFF
    c.wellNormal = IM_COL32(242, 244, 248, 255);    // #F2F4F8
    c.wellHover = IM_COL32(255, 255, 255, 255);     // #FFFFFF
    c.wellSelected = IM_COL32(228, 240, 252, 255);  // #E4F0FC
    c.dividerShadow = IM_COL32(205, 210, 218, 255); // #CDD2DA
    c.dividerLip = IM_COL32(255, 255, 255, 255);    // #FFFFFF
    c.missingSpriteWell = IM_COL32(218, 221, 228, 255);
  } else {
    c.outerShadow = IM_COL32(14, 15, 17, 255);      // #0E0F11
    c.outerLip = IM_COL32(52, 56, 64, 255);         // #343840
    c.wellNormal = IM_COL32(22, 24, 27, 255);       // #16181B
    c.wellHover = IM_COL32(34, 37, 43, 255);        // #22252B
    c.wellSelected = IM_COL32(26, 36, 48, 255);     // #1A2430
    c.dividerShadow = IM_COL32(14, 15, 17, 255);    // #0E0F11
    c.dividerLip = IM_COL32(46, 50, 58, 255);       // #2E323A
    c.missingSpriteWell = IM_COL32(42, 45, 50, 255);
  }

  const bool hasMatchingContext =
      ImGui::GetCurrentContext() != nullptr &&
      (SC::IsLightTheme() == isLightTheme);
  if (hasMatchingContext) {
    c.roundedNormalBg = ImGui::GetColorU32(ImGuiCol_FrameBg);
    c.roundedHoverBg = ImGui::GetColorU32(ImGuiCol_FrameBgHovered);
    c.roundedPressedBg = ImGui::GetColorU32(ImGuiCol_FrameBgActive);
    c.roundedSelectedBg = ImGui::GetColorU32(SC::FieldTint(SC::INFO, 0.24f));
    c.roundedEmptyBg = scaleColorAlpha(c.roundedNormalBg, 0.55f);
    c.roundedBorderNormal = ImGui::GetColorU32(ImGuiCol_Border);
    c.roundedBorderHover = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    c.roundedBorderSelected = ImGui::GetColorU32(SC::INFO);
    c.roundedDivider = scaleColorAlpha(c.roundedBorderNormal, 0.70f);
  } else if (isLightTheme) {
    c.roundedNormalBg = IM_COL32(230, 224, 212, 255);
    c.roundedHoverBg = IM_COL32(214, 209, 196, 255);
    c.roundedPressedBg = IM_COL32(196, 191, 178, 255);
    c.roundedSelectedBg = IM_COL32(187, 201, 216, 255);
    c.roundedEmptyBg = scaleColorAlpha(c.roundedNormalBg, 0.55f);
    c.roundedBorderNormal = IM_COL32(158, 153, 140, 204);
    c.roundedBorderHover = IM_COL32(107, 107, 117, 255);
    c.roundedBorderSelected = ImGui::ColorConvertFloat4ToU32(SC::INFO);
    c.roundedDivider = scaleColorAlpha(c.roundedBorderNormal, 0.70f);
  } else {
    c.roundedNormalBg = IM_COL32(36, 33, 23, 255);
    c.roundedHoverBg = IM_COL32(46, 41, 33, 255);
    c.roundedPressedBg = IM_COL32(54, 51, 41, 255);
    c.roundedSelectedBg = IM_COL32(39, 56, 71, 255);
    c.roundedEmptyBg = scaleColorAlpha(c.roundedNormalBg, 0.55f);
    c.roundedBorderNormal = IM_COL32(140, 135, 120, 64);
    c.roundedBorderHover = IM_COL32(138, 133, 120, 255);
    c.roundedBorderSelected = ImGui::ColorConvertFloat4ToU32(SC::INFO);
    c.roundedDivider = scaleColorAlpha(c.roundedBorderNormal, 0.70f);
  }
  return c;
}

float activeSlotRounding(
    float rounded_radius,
    std::optional<Core::SlotStyle> style_override) noexcept {
  const Core::SlotStyle style = style_override.value_or(getActiveSlotStyle());
  return (style == Core::SlotStyle::Rounded) ? std::max(0.0f, rounded_radius)
                                             : 0.0f;
}

void drawSpriteSlotChrome(ImDrawList *dl, ImVec2 min, ImVec2 max,
                          const SlotChromeOptions &opts,
                          const SlotChromeColors *pre_resolved) {
  if (!dl) {
    return;
  }
  const float alpha = std::clamp(opts.alpha_scale, 0.0f, 1.0f);
  if (alpha <= 0.001f) {
    return;
  }
  const float x0 = std::floor(min.x);
  const float y0 = std::floor(min.y);
  const float x1 = std::floor(max.x);
  const float y1 = std::floor(max.y);
  if (x1 <= x0 + 2.0f || y1 <= y0 + 2.0f) {
    return;
  }

  SlotChromeColors local_colors;
  const SlotChromeColors &colors =
      pre_resolved ? *pre_resolved : (local_colors = resolveSlotChromeColors());
  const Core::SlotStyle style = opts.style_override.value_or(colors.style);

  if (style == Core::SlotStyle::Sunken) {
    drawSunkenChromeImpl(dl, x0, y0, x1, y1, opts, colors, alpha);
  } else {
    drawRoundedChromeImpl(dl, x0, y0, x1, y1, opts, colors, alpha);
  }
}

void drawSlotDividerVertical(ImDrawList *dl, float x, float y0, float y1,
                             const SlotChromeColors &colors,
                             std::optional<Core::SlotStyle> style_override,
                             float alpha_scale) {
  if (!dl) {
    return;
  }
  const float alpha = std::clamp(alpha_scale, 0.0f, 1.0f);
  if (alpha <= 0.001f) {
    return;
  }
  const float dx = std::floor(x);
  const float top = std::floor(y0);
  const float bot = std::floor(y1);
  if (bot <= top) {
    return;
  }
  const Core::SlotStyle style = style_override.value_or(colors.style);
  if (style == Core::SlotStyle::Sunken) {
    dl->AddRectFilled(ImVec2(dx, top), ImVec2(dx + 1.0f, bot),
                      scaleColorAlpha(colors.dividerShadow, alpha), 0.0f);
    dl->AddRectFilled(ImVec2(dx + 1.0f, top), ImVec2(dx + 2.0f, bot),
                      scaleColorAlpha(colors.dividerLip, alpha), 0.0f);
  } else {
    dl->AddLineV(dx, top + 1.0f, bot - 1.0f,
                 scaleColorAlpha(colors.roundedDivider, alpha), 1.0f);
  }
}

} // namespace MapEditor::UI
