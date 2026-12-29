#include "UI/Preferences/PreferencesAppearanceSection.h"

#include "Services/AppSettings.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <imgui.h>
#include <iterator>
#include <ranges>

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {

constexpr float kComboWidth = 220.0f;

struct SlotStyleOption {
  Core::SlotStyle style;
  const char *label;
  const char *active_label;
  const char *description;
  const char *preview_id;
};

constexpr std::array<SlotStyleOption, 2> kSlotStyleOptions = {{
    {Core::SlotStyle::Rounded, "Rounded", "Rounded (Active)",
     "Soft rounded corners with theme-tinted selection", "##SlotPreviewRounded"},
    {Core::SlotStyle::Sunken, "Classic Sunken", "Classic Sunken (Active)",
     "Classic Tibia-style 1px beveled recessed wells", "##SlotPreviewSunken"},
}};

[[nodiscard]] const SlotStyleOption &
findSlotStyleOption(Core::SlotStyle style) noexcept {
  for (const auto &opt : kSlotStyleOptions) {
    if (opt.style == style) {
      return opt;
    }
  }
  return kSlotStyleOptions[0];
}

void renderComboDescription(const char *desc) {
  if (!desc || desc[0] == '\0') {
    return;
  }
  ImGui::SameLine();
  ImGui::BeginGroup();
  ImGui::AlignTextToFramePadding();
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextColored(SC::MutedText(), "%s", desc);
  ImGui::PopTextWrapPos();
  ImGui::EndGroup();
}

void drawSlotPreviewGlyph(ImDrawList *dl, ImVec2 min_pos, ImVec2 max_pos,
                          const char *glyph, ImU32 color) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  const ImVec2 pos(
      std::floor(min_pos.x + ((max_pos.x - min_pos.x) - sz.x) * 0.5f),
      std::floor(min_pos.y + ((max_pos.y - min_pos.y) - sz.y) * 0.5f));
  dl->AddText(pos, color, glyph);
}

bool renderSlotStylePreviewOption(const SlotStyleOption &opt, bool is_active) {
  constexpr float kSlotSz = 32.0f;
  constexpr float kSlotGap = 4.0f;
  constexpr float kLabelGap = 4.0f;
  constexpr float kSlotsW = kSlotSz * 2.0f + kSlotGap;

  const char *header = is_active ? opt.active_label : opt.label;
  float label_w = 0.0f;
  float label_h = 0.0f;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    // Size from active_label so toggling styles never shifts sibling preview blocks horizontally.
    const ImVec2 lsz = ImGui::CalcTextSize(opt.active_label);
    label_w = lsz.x;
    label_h = lsz.y;
  }

  const float block_w = std::max(kSlotsW, std::ceil(label_w));
  const float block_h = std::ceil(label_h + kLabelGap + kSlotSz);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const bool clicked =
      ImGui::InvisibleButton(opt.preview_id, ImVec2(block_w, block_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImU32 title_col = ImGui::GetColorU32(
        is_active ? SC::InfoText()
                  : (hovered ? SC::HeaderText() : SC::MutedText()));
    dl->AddText(ImVec2(std::floor(origin.x), std::floor(origin.y)), title_col,
                header);
  }

  const float slot_y = std::floor(origin.y + label_h + kLabelGap);
  const ImVec2 s0_min(std::floor(origin.x), slot_y);
  const ImVec2 s0_max(s0_min.x + kSlotSz, s0_min.y + kSlotSz);
  const ImVec2 s1_min(s0_max.x + kSlotGap, slot_y);
  const ImVec2 s1_max(s1_min.x + kSlotSz, s1_min.y + kSlotSz);

  {
    ScopedSlotStyle scoped(opt.style);
    drawSpriteSlotChrome(dl, s0_min, s0_max, {.hovered = hovered});
    drawSpriteSlotChrome(dl, s1_min, s1_max, {.selected = true});
  }

  drawSlotPreviewGlyph(dl, s0_min, s0_max, ICON_FA_CUBE,
                       ImGui::GetColorU32(SC::TextPrimary()));
  drawSlotPreviewGlyph(dl, s1_min, s1_max, ICON_FA_SHIELD,
                       ImGui::GetColorU32(SC::InfoText()));

  std::array<char, 128> tip_buf{};
  Utils::SetTooltipOnHover(::MapEditor::Utils::formatToStack(
      tip_buf, "{}: {}", opt.label, opt.description));
  return clicked;
}

} // namespace

void PreferencesAppearanceSection::render(
    const PreferencesEditorContext &ctx) const {
  if (!ImGui::CollapsingHeader(ICON_FA_PALETTE " Theme & Appearance",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  renderThemeSelector(ctx);
  if (ctx.app_settings) {
    renderSlotStyleSelector(ctx);
  }
  ImGui::Spacing();
}

void PreferencesAppearanceSection::renderThemeSelector(
    const PreferencesEditorContext &ctx) const {
  ImGui::TextUnformatted("Select Theme");

  const char *current_name =
      ctx.theme_ptr ? GetThemeName(*ctx.theme_ptr) : "Select Theme";
  ImGui::SetNextItemWidth(kComboWidth);
  if (ImGui::BeginCombo("##ThemeCombo", current_name)) {
    for (const auto &theme : AVAILABLE_THEMES) {
      ImGui::PushID(static_cast<int>(theme.type));
      const bool is_selected = ctx.theme_ptr && (*ctx.theme_ptr == theme.type);
      const char *theme_icon =
          (theme.type == ThemeType::DocumentDark ||
           theme.type == ThemeType::DocumentMidnight)
              ? ICON_FA_MOON
              : (theme.type == ThemeType::DocumentLight ? ICON_FA_SUN
                                                        : ICON_FA_CIRCLE);
      ImGui::PushStyleColor(ImGuiCol_Text, theme.preview_color);
      ImGui::TextUnformatted(ICON_FA_SQUARE);
      ImGui::PopStyleColor();
      ImGui::SameLine();
      std::array<char, 96> label_buf{};
      const auto label = ::MapEditor::Utils::formatToStack(
          label_buf, "{} {}", theme_icon, theme.name);
      if (ImGui::Selectable(label.data(), is_selected)) {
        ApplyTheme(theme.type);
        if (ctx.theme_ptr) {
          *ctx.theme_ptr = theme.type;
        }
        ctx.notifySettingsChanged();
      }
      if (theme.description) {
        Utils::SetTooltipOnHover(theme.description);
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  if (ctx.theme_ptr) {
    const auto it = std::ranges::find_if(
        AVAILABLE_THEMES,
        [&ctx](const ThemeInfo &ti) { return ti.type == *ctx.theme_ptr; });
    if (it != std::end(AVAILABLE_THEMES)) {
      renderComboDescription(it->description);
    }
  }
}

void PreferencesAppearanceSection::renderSlotStyleSelector(
    const PreferencesEditorContext &ctx) const {
  auto &app_settings = *ctx.app_settings;

  ImGui::Spacing();
  ImGui::TextUnformatted("Tile / Slot Style");

  const SlotStyleOption &active_opt = findSlotStyleOption(app_settings.slotStyle);
  ImGui::SetNextItemWidth(kComboWidth);
  if (ImGui::BeginCombo("##SlotStyleCombo", active_opt.label)) {
    for (const auto &opt : kSlotStyleOptions) {
      ImGui::PushID(static_cast<int>(opt.style));
      const bool is_sel = (app_settings.slotStyle == opt.style);
      if (ImGui::Selectable(opt.label, is_sel)) {
        app_settings.slotStyle = opt.style;
        setActiveSlotStyle(opt.style);
        ctx.notifySettingsChanged();
      }
      Utils::SetTooltipOnHover(opt.description);
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  renderComboDescription(findSlotStyleOption(app_settings.slotStyle).description);

  ImGui::Spacing();
  if (ImGui::BeginChild("##SlotStylePreview", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    for (size_t i = 0; i < kSlotStyleOptions.size(); ++i) {
      if (i > 0) {
        ImGui::SameLine(0.0f, 24.0f);
      }
      const auto &opt = kSlotStyleOptions[i];
      if (renderSlotStylePreviewOption(opt,
                                       app_settings.slotStyle == opt.style)) {
        if (app_settings.slotStyle != opt.style) {
          app_settings.slotStyle = opt.style;
          setActiveSlotStyle(opt.style);
          ctx.notifySettingsChanged();
        }
      }
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI
