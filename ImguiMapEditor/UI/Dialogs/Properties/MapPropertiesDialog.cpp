#include "UI/Dialogs/Properties/MapPropertiesDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <initializer_list>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace {

namespace SC = SemanticColors;

[[nodiscard]] float
computeClusterButtonWidth(std::initializer_list<const char *> labels,
                          float pad_x, float min_w) {
  float width = min_w;
  for (const char *lbl : labels) {
    if (lbl) {
      width = std::max(width, ImGui::CalcTextSize(lbl).x + pad_x);
    }
  }
  return width;
}

bool renderAccentButton(const char *label, const ImVec2 &size,
                        const ImVec4 &accent) {
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
  const bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleColor(4);
  return clicked;
}

bool renderCancelButton(const char *label, const ImVec2 &size) {
  ImVec4 cancel_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  cancel_bg.w *= 0.45f;
  ImGui::PushStyleColor(ImGuiCol_Button, cancel_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  const bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  return clicked;
}

MapPropertiesDialog::Result renderDialogFooter(bool requires_converted_copy,
                                               bool has_pending_changes) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float sp = style.ItemSpacing.x;
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float btn_h = ImGui::GetFrameHeight();

  if (requires_converted_copy) {
    // Pattern A right-aligned equal-width cluster: [Save Converted Copy...] [Cancel]
    constexpr const char *kConvertLabel =
        ICON_FA_ARROW_RIGHT_ARROW_LEFT " Save Converted Copy...";
    constexpr const char *kCancelLabel = "Cancel";
    const float btn_w = computeClusterButtonWidth(
        {kConvertLabel, kCancelLabel}, pad_x, Config::UI::MODAL_BUTTON_W);
    const float total_w = btn_w * 2.0f + sp;
    const float start_x =
        std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

    MapPropertiesDialog::Result res = MapPropertiesDialog::Result::None;
    if (renderAccentButton(kConvertLabel, ImVec2(btn_w, btn_h), SC::INFO)) {
      res = MapPropertiesDialog::Result::SaveConvertedCopy;
    }
    Utils::SetTooltipOnHover(
        "Save a converted copy of this map using the proposed format (Enter)");

    ImGui::SameLine(0.0f, sp);
    if (renderCancelButton(kCancelLabel, ImVec2(btn_w, btn_h))) {
      res = MapPropertiesDialog::Result::Cancelled;
    }
    Utils::SetTooltipOnHover("Discard changes (Esc)");
    return res;
  }

  // Pattern A right-aligned equal-width cluster: [Apply] [Save] [Cancel]
  constexpr const char *kApplyLabel = ICON_FA_FLOPPY_DISK " Apply";
  constexpr const char *kSaveLabel = ICON_FA_CHECK " Save";
  constexpr const char *kCancelLabel = "Cancel";
  const float btn_w = computeClusterButtonWidth(
      {kApplyLabel, kSaveLabel, kCancelLabel}, pad_x, Config::UI::MODAL_BUTTON_W);
  const float total_w = btn_w * 3.0f + sp * 2.0f;
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

  MapPropertiesDialog::Result res = MapPropertiesDialog::Result::None;
  ImGui::BeginDisabled(!has_pending_changes);
  if (ImGui::Button(kApplyLabel, ImVec2(btn_w, btn_h))) {
    res = MapPropertiesDialog::Result::Applied;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      has_pending_changes ? "Apply map properties without closing"
                          : "No pending changes to apply",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, sp);
  if (renderAccentButton(kSaveLabel, ImVec2(btn_w, btn_h), SC::INFO)) {
    res = MapPropertiesDialog::Result::Confirmed;
  }
  Utils::SetTooltipOnHover("Apply map properties and close (Enter)");

  ImGui::SameLine(0.0f, sp);
  if (renderCancelButton(kCancelLabel, ImVec2(btn_w, btn_h))) {
    res = MapPropertiesDialog::Result::Cancelled;
  }
  Utils::SetTooltipOnHover("Discard changes (Esc)");
  return res;
}

} // namespace

void MapPropertiesDialog::open(
    const Services::Properties::MapPropertyEdit &edit,
    const Services::Properties::MapMetadataSummary &metadata,
    bool is_supported) {
  edit_ = edit;
  baseline_edit_ = edit;
  metadata_ = metadata;
  is_supported_ = is_supported;
  remap_fluid_subtypes_ = false;
  is_open_ = true;
  just_opened_ = true;
}

MapPropertiesDialog::Result MapPropertiesDialog::render() {
  if (!is_open_) {
    return Result::None;
  }

  constexpr float kSupportedW = 860.0f;
  constexpr float kSupportedH = 580.0f;
  constexpr float kMinSupportedW = 700.0f;
  constexpr float kMinSupportedH = 440.0f;
  constexpr float kUnsupportedW = 420.0f;
  constexpr float kUnsupportedH = 148.0f;

  if (just_opened_) {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const ImVec2 init_size = is_supported_
                                 ? ImVec2(kSupportedW, kSupportedH)
                                 : ImVec2(kUnsupportedW, kUnsupportedH);
    ImGui::SetNextWindowSize(init_size, ImGuiCond_Always);
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }

  if (is_supported_) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(kMinSupportedW, kMinSupportedH),
                                        ImVec2(FLT_MAX, FLT_MAX));
  } else {
    ImGui::SetNextWindowSizeConstraints(ImVec2(kUnsupportedW, kUnsupportedH),
                                        ImVec2(640.0f, 320.0f));
  }

  Result result = Result::None;
  bool open_flag = is_open_;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

  if (ImGui::Begin("Map Properties###MapPropertiesDialog", &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;

    if (!is_supported_) {
      ImGui::Spacing();
      ImGui::TextColored(SC::WarningText(), "%s", ICON_FA_TRIANGLE_EXCLAMATION);
      ImGui::SameLine();
      ImGui::TextWrapped("Map properties are not supported for SEC maps.");
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      constexpr const char *kCloseLabel = "Close";
      const float btn_w = computeClusterButtonWidth(
          {kCloseLabel}, pad_x, Config::UI::MODAL_BUTTON_W);
      const float start_x =
          std::max(0.0f, ImGui::GetContentRegionAvail().x - btn_w);
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);
      if (renderCancelButton(kCloseLabel,
                             ImVec2(btn_w, ImGui::GetFrameHeight()))) {
        result = Result::Cancelled;
      }
      Utils::SetTooltipOnHover("Close window (Esc)");

      if (result == Result::None &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
          ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        result = Result::Cancelled;
      }
    } else {
      const float footer_h =
          ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
      const float content_h =
          std::max(180.0f, ImGui::GetContentRegionAvail().y - footer_h);

      MapPropertiesPanel::RenderResult panel_res{};
      if (ImGui::BeginChild("##MapPropsContent", ImVec2(0.0f, content_h),
                            ImGuiChildFlags_None)) {
        const MapPropertiesPanel::RenderOptions panel_opts{
            .client_version = client_version_,
            .detected_fluid_mapping = detected_fluid_mapping_,
            .lock_workspace_intent = lock_workspace_intent_,
            .format_analysis =
                has_format_analysis_ ? &format_analysis_ : nullptr,
            .remap_fluid_subtypes = &remap_fluid_subtypes_,
        };
        panel_res = panel_.render(edit_, metadata_, panel_opts);
      }
      ImGui::EndChild();

      ImGui::Separator();
      ImGui::Spacing();

      const bool converted_copy_required = requiresConvertedCopy();
      result =
          renderDialogFooter(converted_copy_required, hasPendingChanges());

      if (result == Result::None &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        const bool enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
        if (!ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
          result = Result::Cancelled;
        } else if (enter_pressed &&
                   (!panel_res.multiline_text_active ||
                    ImGui::GetIO().KeyCtrl)) {
          result = converted_copy_required ? Result::SaveConvertedCopy
                                           : Result::Confirmed;
        }
      }
    }
  }
  ImGui::End();

  if (!open_flag && result == Result::None) {
    result = Result::Cancelled;
  }

  if (result == Result::Confirmed || result == Result::SaveConvertedCopy ||
      result == Result::Cancelled) {
    is_open_ = false;
    just_opened_ = false;
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
