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
  const ImVec4 base =
      isLightTheme ? SC::Darken(SC::SAVED, 0.18f) : SC::Darken(SC::SAVED, 0.10f);
  const ImVec4 peak =
      isLightTheme ? SC::SAVED : SC::Lighten(SC::SAVED, 0.18f);
  return ImGui::ColorConvertFloat4ToU32(SC::detail::BlendRgb(base, peak, t, 1.0f));
}

struct SlotSurfaceTokens {
  ImVec4 window_bg{};
  ImVec4 frame_bg{};
  ImVec4 frame_hover{};
  ImVec4 frame_active{};
  ImVec4 border{};
  ImVec4 text_disabled{};
};

[[nodiscard]] ImVec4 compositeOpaque(const ImVec4 &base,
                                     const ImVec4 &fg) noexcept {
  const ImVec4 c = SC::detail::ClampRgb(fg);
  return (c.w < 1.0f) ? SC::detail::BlendRgb(base, c, c.w, 1.0f) : c;
}

[[nodiscard]] SlotSurfaceTokens
resolveSlotSurfaceTokens(bool isLightTheme, bool hasMatchingContext) noexcept {
  SlotSurfaceTokens surf{};
  if (hasMatchingContext) {
    const ImVec4 raw_win =
        SC::detail::ClampRgb(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    surf.window_bg = ImVec4(raw_win.x, raw_win.y, raw_win.z, 1.0f);
    surf.frame_bg =
        compositeOpaque(surf.window_bg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    surf.frame_hover = compositeOpaque(
        surf.window_bg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    surf.frame_active = compositeOpaque(
        surf.window_bg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
    surf.border = SC::detail::ClampRgb(ImGui::GetStyleColorVec4(ImGuiCol_Border));
    surf.text_disabled =
        SC::detail::ClampRgb(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    return surf;
  }

  if (isLightTheme) {
    surf.window_bg = SC::VALUE;
    surf.frame_bg = SC::Darken(SC::VALUE, 0.06f);
    surf.frame_hover = SC::Darken(SC::VALUE, 0.11f);
    surf.frame_active = SC::Darken(SC::VALUE, 0.17f);
    surf.border = ImVec4(SC::LABEL.x, SC::LABEL.y, SC::LABEL.z, 0.75f);
    surf.text_disabled = SC::EMPTY;
  } else {
    surf.window_bg = SC::Darken(SC::EMPTY, 0.29f);
    surf.frame_bg = SC::Darken(SC::EMPTY, 0.22f);
    surf.frame_hover = SC::Darken(SC::EMPTY, 0.16f);
    surf.frame_active = SC::Darken(SC::EMPTY, 0.11f);
    surf.border = ImVec4(SC::LABEL.x, SC::LABEL.y, SC::LABEL.z, 0.35f);
    surf.text_disabled = SC::LABEL;
  }
  return surf;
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

Core::SlotStyle getActiveSlotStyle() noexcept {
  const auto *ctx = tryGetImGuiContextData();
  return ctx ? ctx->slot_style : Core::SlotStyle::Rounded;
}

void setActiveSlotStyle(Core::SlotStyle style) noexcept {
  if (auto *ctx = tryGetImGuiContextData()) {
    ctx->slot_style = style;
  }
}

ScopedSlotStyle::ScopedSlotStyle(Core::SlotStyle style) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  if (auto *existing = tryGetImGuiContextData()) {
    prev_style_ = existing->slot_style;
    existing->slot_style = style;
    mode_ = RestoreMode::RestoreValue;
    return;
  }
  if (ImGui::GetIO().UserData == nullptr) {
    local_ctx_.slot_style = style;
    if (attachImGuiContextData(&local_ctx_)) {
      mode_ = RestoreMode::DetachLocal;
    }
  }
}

ScopedSlotStyle::~ScopedSlotStyle() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  if (mode_ == RestoreMode::RestoreValue) {
    if (auto *existing = tryGetImGuiContextData()) {
      existing->slot_style = prev_style_;
    }
  } else if (mode_ == RestoreMode::DetachLocal) {
    (void)detachImGuiContextData(&local_ctx_);
  }
}

SlotChromeColors resolveSlotChromeColors() {
  return resolveSlotChromeColors(SC::IsLightTheme());
}

SlotChromeColors resolveSlotChromeColors(bool isLightTheme) {
  SlotChromeColors c;
  c.style = getActiveSlotStyle();
  c.isLightTheme = isLightTheme;

  const bool hasMatchingContext =
      ImGui::GetCurrentContext() != nullptr &&
      (SC::IsLightTheme() == isLightTheme);
  const SlotSurfaceTokens surf =
      resolveSlotSurfaceTokens(isLightTheme, hasMatchingContext);
  const auto toU32 = [hasMatchingContext](const ImVec4 &col) noexcept -> ImU32 {
    return hasMatchingContext ? ImGui::GetColorU32(col)
                              : ImGui::ColorConvertFloat4ToU32(col);
  };

  c.selectionBorder = toU32(SC::INFO);

  if (isLightTheme) {
    const ImVec4 base =
        SC::detail::BlendRgb(surf.window_bg, surf.frame_bg, 0.50f, 1.0f);
    const ImVec4 well_norm =
        (SC::RelativeLuminance(base) > 0.82f) ? SC::Darken(base, 0.05f) : base;
    c.outerShadow = toU32(SC::Darken(well_norm, 0.22f));
    c.outerLip = toU32(SC::Lighten(surf.window_bg, 0.10f));
    c.wellNormal = toU32(well_norm);
    c.wellHover = toU32(SC::Lighten(well_norm, 0.06f));
    c.wellSelected = toU32(SC::detail::BlendRgb(well_norm, SC::INFO, 0.18f, 1.0f));
    c.dividerShadow = toU32(SC::Darken(well_norm, 0.13f));
    c.dividerLip = c.outerLip;
    c.missingSpriteWell = toU32(SC::Darken(well_norm, 0.09f));
  } else {
    const ImVec4 base =
        SC::detail::BlendRgb(surf.window_bg, surf.frame_bg, 0.35f, 1.0f);
    const ImVec4 well_norm = SC::Darken(base, 0.03f);
    c.outerShadow = toU32(SC::Darken(well_norm, 0.06f));
    c.outerLip = toU32(SC::Lighten(surf.frame_bg, 0.10f));
    c.wellNormal = toU32(well_norm);
    c.wellHover = toU32(SC::Lighten(well_norm, 0.06f));
    c.wellSelected = toU32(SC::detail::BlendRgb(well_norm, SC::INFO, 0.22f, 1.0f));
    c.dividerShadow = c.outerShadow;
    c.dividerLip = toU32(SC::Lighten(surf.frame_bg, 0.07f));
    c.missingSpriteWell = toU32(SC::Lighten(well_norm, 0.08f));
  }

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
  } else {
    c.roundedNormalBg = toU32(surf.frame_bg);
    c.roundedHoverBg = toU32(surf.frame_hover);
    c.roundedPressedBg = toU32(surf.frame_active);
    c.roundedSelectedBg =
        toU32(SC::detail::BlendRgb(surf.frame_bg, SC::INFO, 0.24f, 1.0f));
    c.roundedEmptyBg = scaleColorAlpha(c.roundedNormalBg, 0.55f);
    c.roundedBorderNormal = toU32(surf.border);
    c.roundedBorderHover = toU32(surf.text_disabled);
    c.roundedBorderSelected = toU32(SC::INFO);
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
