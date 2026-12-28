#include "UI/Widgets/HighlightPreferencesSection.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/HighlightPalette.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>

namespace MapEditor::UI::Widgets {
namespace {

namespace SC = SemanticColors;

void drawTerrainPreviewCard(
    ImDrawList *dl, ImVec2 origin, float width, float height,
    const char *caption, bool dark_scene, bool preview_translucent,
    const MapEditor::Utils::ResolvedHighlightColors &style) {
  const ImVec2 p0(std::floor(origin.x), std::floor(origin.y));
  const ImVec2 p1(std::floor(origin.x + width), std::floor(origin.y + height));

  const ImU32 bg_a =
      dark_scene ? IM_COL32(31, 34, 41, 255) : IM_COL32(232, 238, 245, 255);
  const ImU32 bg_b =
      dark_scene ? IM_COL32(38, 42, 50, 255) : IM_COL32(216, 226, 236, 255);
  const ImU32 grid_col =
      dark_scene ? IM_COL32(58, 63, 74, 150) : IM_COL32(175, 188, 202, 175);
  const ImU32 frame_col = ImGui::GetColorU32(ImGuiCol_Border);

  dl->PushClipRect(p0, p1, true);
  dl->AddRectFilled(p0, p1, bg_a, 3.0f);

  // Checkerboard 2.5D tile grid backdrop (24px tiles).
  constexpr float kTile = 24.0f;
  const int cols = static_cast<int>(std::ceil(width / kTile));
  const int rows = static_cast<int>(std::ceil(height / kTile));
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) {
      if (((r + c) & 1) != 0) {
        const ImVec2 t0(p0.x + static_cast<float>(c) * kTile,
                        p0.y + static_cast<float>(r) * kTile);
        const ImVec2 t1(t0.x + kTile, t0.y + kTile);
        dl->AddRectFilled(t0, t1, bg_b);
      }
    }
  }
  for (int c = 1; c < cols; ++c) {
    const float gx = p0.x + static_cast<float>(c) * kTile;
    dl->AddLine(ImVec2(gx, p0.y), ImVec2(gx, p1.y), grid_col, 1.0f);
  }
  for (int r = 1; r < rows; ++r) {
    const float gy = p0.y + static_cast<float>(r) * kTile;
    dl->AddLine(ImVec2(p0.x, gy), ImVec2(p1.x, gy), grid_col, 1.0f);
  }

  // Stylized 8-point stepped Tibia pillar/crest silhouette centered on the grid.
  const float cx = std::floor(p0.x + width * 0.56f);
  const float cy = std::floor(p0.y + height * 0.58f);
  const std::array<ImVec2, 8> sil_pts = {{
      ImVec2(cx - 12.0f, cy - 18.0f),
      ImVec2(cx + 4.0f, cy - 18.0f),
      ImVec2(cx + 10.0f, cy - 9.0f),
      ImVec2(cx + 15.0f, cy - 4.0f),
      ImVec2(cx + 15.0f, cy + 12.0f),
      ImVec2(cx - 16.0f, cy + 12.0f),
      ImVec2(cx - 16.0f, cy - 5.0f),
      ImVec2(cx - 12.0f, cy - 11.0f),
  }};

  const int sprite_alpha = preview_translucent ? 198 : 255;
  const int hi_alpha = preview_translucent ? 172 : 220;
  const ImU32 sprite_fill = dark_scene ? IM_COL32(94, 102, 114, sprite_alpha)
                                       : IM_COL32(124, 134, 148, sprite_alpha);
  const ImU32 sprite_hi = dark_scene ? IM_COL32(138, 148, 162, hi_alpha)
                                     : IM_COL32(166, 176, 190, hi_alpha);
  dl->AddConcavePolyFilled(sil_pts.data(), static_cast<int>(sil_pts.size()),
                           sprite_fill);
  dl->AddRectFilled(ImVec2(cx - 10.0f, cy - 14.0f),
                    ImVec2(cx + 2.0f, cy - 2.0f), sprite_hi);

  // Modern silhouette wash + contrast halo + outline core.
  if (style.wash_fill.a > 0.001f) {
    dl->AddConcavePolyFilled(sil_pts.data(), static_cast<int>(sil_pts.size()),
                             style.wash_fill.toAbgr32());
  }
  dl->AddPolyline(sil_pts.data(), static_cast<int>(sil_pts.size()),
                  style.contrast_halo.toAbgr32(), style.halo_width_px,
                  ImDrawFlags_Closed);
  dl->AddPolyline(sil_pts.data(), static_cast<int>(sil_pts.size()),
                  style.outline_core.toAbgr32(), style.core_width_px,
                  ImDrawFlags_Closed);

  // Small caption pill on top-left corner for guaranteed WCAG readability.
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImVec2 tsz = ImGui::CalcTextSize(caption);
    const ImVec2 pill0(p0.x + 5.0f, p0.y + 4.0f);
    const ImVec2 pill1(pill0.x + tsz.x + 8.0f, pill0.y + tsz.y + 4.0f);
    const ImU32 pill_bg =
        dark_scene ? IM_COL32(14, 16, 20, 210) : IM_COL32(252, 253, 255, 225);
    const ImU32 pill_txt =
        dark_scene ? IM_COL32(235, 239, 245, 255) : IM_COL32(28, 34, 42, 255);
    dl->AddRectFilled(pill0, pill1, pill_bg, 2.0f);
    dl->AddText(ImVec2(pill0.x + 4.0f, pill0.y + 2.0f), pill_txt, caption);
  }

  dl->PopClipRect();
  dl->AddRect(p0, p1, frame_col, 3.0f, 1.0f, ImDrawFlags_None);
}

[[nodiscard]] bool
isDefaultHighlightSettings(const Core::HighlightSettings &s) noexcept {
  return s.mode == Core::HighlightMode::Modern && s.modern_pulse &&
         !s.modern_preview_translucent &&
         Core::isHighlightRgbEqual8Bit(s.modern_color,
                                       Core::kDefaultModernHighlightRgb);
}

} // namespace

bool renderHighlightPreferencesSection(Core::HighlightSettings &settings) {
  if (!ImGui::CollapsingHeader(ICON_FA_HIGHLIGHTER " Highlighting & Previews",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return false;
  }

  bool should_persist = false;
  ImGui::Spacing();

  const float frame_h = ImGui::GetFrameHeight();
  const float mode_btn_w =
      Utils::computeClusterButtonWidth({"Classic", "Modern"}, 92.0f, 16.0f);
  const ImVec2 mode_btn_size(mode_btn_w, frame_h);

  const bool is_classic = (settings.mode == Core::HighlightMode::Classic);
  const bool is_modern = !is_classic;

  const bool classic_clicked =
      is_classic
          ? Utils::renderAccentButton("Classic##HighlightModeClassic", SC::INFO,
                                      mode_btn_size)
          : Utils::renderNeutralButton("Classic##HighlightModeClassic",
                                       mode_btn_size);
  if (classic_clicked && !is_classic) {
    settings.mode = Core::HighlightMode::Classic;
    should_persist = true;
  }
  Utils::SetTooltipOnHover(
      "Classic RME item darkening tint and translucent brush ghost previews.");

  ImGui::SameLine();

  const bool modern_clicked =
      is_modern
          ? Utils::renderAccentButton("Modern##HighlightModeModern", SC::INFO,
                                      mode_btn_size)
          : Utils::renderNeutralButton("Modern##HighlightModeModern",
                                       mode_btn_size);
  if (modern_clicked && !is_modern) {
    settings.mode = Core::HighlightMode::Modern;
    should_persist = true;
  }
  Utils::SetTooltipOnHover(
      "Crisp sprite silhouettes, WYSIWYG brush previews, and optional pulsing "
      "glow.");

  ImGui::SameLine();
  ImGui::BeginGroup();
  ImGui::AlignTextToFramePadding();
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextColored(
      SC::MutedText(), "%s",
      (settings.mode == Core::HighlightMode::Classic)
          ? "Classic RME shade/tint (fixed, no extra controls)"
          : "WYSIWYG previews, sprite silhouettes & optional glow");
  ImGui::PopTextWrapPos();
  ImGui::EndGroup();

  // Strict Classic rule: zero Modern controls are rendered when Classic is active.
  if (settings.mode == Core::HighlightMode::Classic) {
    ImGui::Spacing();
    return should_persist;
  }

  ImGui::Spacing();
  ImGui::TextUnformatted("Highlight Color");

  // Row of 6 curated quick-pick color swatches + RGB picker + Reset icon.
  constexpr float kSwatchSz = 22.0f;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float swatch_y_off =
      std::max(0.0f, std::floor((frame_h - kSwatchSz) * 0.5f));
  for (size_t i = 0; i < Core::kModernHighlightPresets.size(); ++i) {
    const auto &preset = Core::kModernHighlightPresets[i];
    if (i > 0u) {
      ImGui::SameLine(0.0f, 6.0f);
    }
    ImGui::PushID(static_cast<int>(i));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(
        "##HighlightSwatch", ImVec2(kSwatchSz, std::max(kSwatchSz, frame_h)));
    const bool hovered = ImGui::IsItemHovered();
    const bool active =
        Core::isHighlightRgbEqual8Bit(settings.modern_color, preset.rgb);

    const ImVec2 s0(std::floor(pos.x), std::floor(pos.y + swatch_y_off));
    const ImVec2 s1(s0.x + kSwatchSz, s0.y + kSwatchSz);
    const ImVec4 swatch_col(preset.rgb[0], preset.rgb[1], preset.rgb[2], 1.0f);
    dl->AddRectFilled(s0, s1, ImGui::ColorConvertFloat4ToU32(swatch_col), 3.0f);

    const ImU32 border_col = active
                                 ? ImGui::GetColorU32(SC::TextPrimary())
                                 : (hovered ? ImGui::GetColorU32(SC::HeaderText())
                                            : ImGui::GetColorU32(ImGuiCol_Border));
    dl->AddRect(s0, s1, border_col, 3.0f, active ? 2.0f : 1.0f,
                ImDrawFlags_None);

    if (active) {
      const ImVec2 csz = ImGui::CalcTextSize(ICON_FA_CHECK);
      const ImVec2 cpos(std::floor(s0.x + (kSwatchSz - csz.x) * 0.5f),
                        std::floor(s0.y + (kSwatchSz - csz.y) * 0.5f));
      dl->AddText(cpos, ImGui::GetColorU32(SC::AccentButtonText(swatch_col)),
                  ICON_FA_CHECK);
    }

    if (clicked && !active) {
      settings.modern_color = preset.rgb;
      should_persist = true;
    }

    std::array<char, 96> tip_buf{};
    if (i == 0u) {
      Utils::SetTooltipOnHover(MapEditor::Utils::formatToStack(
          tip_buf, "{} ({}) - Default", preset.name, preset.hex));
    } else {
      Utils::SetTooltipOnHover(MapEditor::Utils::formatToStack(
          tip_buf, "{} ({})", preset.name, preset.hex));
    }
    ImGui::PopID();
  }

  ImGui::SameLine(0.0f, 12.0f);
  ImGui::SetNextItemWidth(180.0f);
  ImGui::ColorEdit3("##ModernHighlightColor", settings.modern_color.data(),
                    ImGuiColorEditFlags_NoAlpha |
                        ImGuiColorEditFlags_DisplayHex |
                        ImGuiColorEditFlags_PickerHueBar);
  if (ImGui::IsItemDeactivatedAfterEdit()) {
    settings.modern_color = Core::sanitizeHighlightRgb(settings.modern_color);
    should_persist = true;
  }
  Utils::SetTooltipOnHover(
      "Custom RGB highlight accent color (contrast halo, wash, and pulse are "
      "derived automatically).");

  ImGui::SameLine();
  const bool at_defaults = isDefaultHighlightSettings(settings);
  ImGui::BeginDisabled(at_defaults);
  if (ImGui::Button(ICON_FA_ROTATE_LEFT "##ResetHighlightDefaults",
                    ImVec2(frame_h, frame_h))) {
    settings = Core::HighlightSettings{};
    should_persist = true;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      "Reset highlighting to defaults (Modern, Search Gold #FFC444, Pulse On, "
      "Solid preview)",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Spacing();

  constexpr const char *kPulseLabel = "Enable pulse animation";
  constexpr const char *kTranslucentLabel = "Translucent brush preview";
  const ImGuiStyle &imgui_style = ImGui::GetStyle();
  const float cb1_w =
      frame_h + imgui_style.ItemInnerSpacing.x + ImGui::CalcTextSize(kPulseLabel).x;
  const float cb2_w = frame_h + imgui_style.ItemInnerSpacing.x +
                      ImGui::CalcTextSize(kTranslucentLabel).x;
  const float avail_toggles_w = ImGui::GetContentRegionAvail().x;
  const bool fit_same_line =
      avail_toggles_w >= 390.0f && avail_toggles_w >= (cb1_w + 16.0f + cb2_w);

  if (ImGui::Checkbox("Enable pulse animation##ModernHighlightPulse",
                      &settings.modern_pulse)) {
    should_persist = true;
  }
  Utils::SetTooltipOnHover(
      "Gently pulses silhouette glow in Modern mode. "
      "Disable for crisp static contours.");

  if (fit_same_line) {
    ImGui::SameLine(0.0f, 16.0f);
  }
  if (ImGui::Checkbox("Translucent brush preview##ModernPreviewTranslucent",
                      &settings.modern_preview_translucent)) {
    should_persist = true;
  }
  Utils::SetTooltipOnHover(
      "OFF (default): crisp 100% solid WYSIWYG brush previews. "
      "ON: renders newly placed brush sprites at ~78% opacity so underlying "
      "terrain remains faintly visible.");

  ImGui::Spacing();
  if (ImGui::BeginChild("##HighlightLivePreview", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders |
                            ImGuiChildFlags_AutoResizeY)) {
    const double now = ImGui::GetTime();
    const auto style = MapEditor::Utils::resolveHighlightColors(
        settings, Core::HighlightContext::BrushPreview, 1.0f, now, false);

    constexpr float kCardH = 60.0f;
    constexpr float kGap = 8.0f;
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float card_w = std::max(120.0f, std::floor((avail_w - kGap) * 0.5f));

    const ImVec2 p_left = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(card_w, kCardH));
    ImGui::SameLine(0.0f, kGap);
    const ImVec2 p_right = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(card_w, kCardH));

    ImDrawList *preview_dl = ImGui::GetWindowDrawList();
    drawTerrainPreviewCard(preview_dl, p_left, card_w, kCardH, "Dark Cave",
                           true, settings.modern_preview_translucent, style);
    drawTerrainPreviewCard(preview_dl, p_right, card_w, kCardH, "Bright Snow",
                           false, settings.modern_preview_translucent, style);
  }
  ImGui::EndChild();

  ImGui::Spacing();
  return should_persist;
}

} // namespace MapEditor::UI::Widgets
