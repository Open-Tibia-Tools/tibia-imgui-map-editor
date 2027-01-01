#include "UI/Dialogs/Properties/MapPropertiesDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <imgui.h>
#include <utility>

namespace MapEditor {
namespace UI {

namespace {

namespace SC = SemanticColors;

MapPropertiesDialog::Result renderDialogFooter(bool requires_converted_copy,
                                               bool has_pending_changes) {
  const float btn_h = ImGui::GetFrameHeight();

  if (requires_converted_copy) {
    // Pattern A right-aligned equal-width cluster: [Save Converted Copy...] [Cancel]
    constexpr const char *kConvertLabel =
        ICON_FA_ARROW_RIGHT_ARROW_LEFT " Save Converted Copy...";
    constexpr const char *kCancelLabel = "Cancel";
    const float btn_w = Utils::computeClusterButtonWidth(
        {kConvertLabel, kCancelLabel}, Config::UI::MODAL_BUTTON_W);
    const ImVec2 btn_size(btn_w, btn_h);
    Utils::alignRightCluster(2u, btn_w);

    MapPropertiesDialog::Result res = MapPropertiesDialog::Result::None;
    if (Utils::renderAccentButton(kConvertLabel, SC::INFO, btn_size)) {
      res = MapPropertiesDialog::Result::SaveConvertedCopy;
    }
    Utils::SetTooltipOnHover(
        "Save a converted copy of this map using the proposed format (Enter)");

    ImGui::SameLine();
    if (Utils::renderSubtleDismissButton(kCancelLabel, btn_size)) {
      res = MapPropertiesDialog::Result::Cancelled;
    }
    Utils::SetTooltipOnHover("Discard changes (Esc)");
    return res;
  }

  // Pattern A right-aligned equal-width cluster: [Apply] [Save] [Cancel]
  constexpr const char *kApplyLabel = ICON_FA_FLOPPY_DISK " Apply";
  constexpr const char *kSaveLabel = ICON_FA_CHECK " Save";
  constexpr const char *kCancelLabel = "Cancel";
  const float btn_w = Utils::computeClusterButtonWidth(
      {kApplyLabel, kSaveLabel, kCancelLabel}, Config::UI::MODAL_BUTTON_W);
  const ImVec2 btn_size(btn_w, btn_h);
  Utils::alignRightCluster(3u, btn_w);

  MapPropertiesDialog::Result res = MapPropertiesDialog::Result::None;
  if (Utils::renderNeutralButton(kApplyLabel, btn_size, !has_pending_changes)) {
    res = MapPropertiesDialog::Result::Applied;
  }
  Utils::SetTooltipOnHover(
      has_pending_changes ? "Apply map properties without closing"
                          : "No pending changes to apply",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  if (Utils::renderAccentButton(kSaveLabel, SC::INFO, btn_size)) {
    res = MapPropertiesDialog::Result::Confirmed;
  }
  Utils::SetTooltipOnHover("Apply map properties and close (Enter)");

  ImGui::SameLine();
  if (Utils::renderSubtleDismissButton(kCancelLabel, btn_size)) {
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
  pending_browse_request_ = std::nullopt;
  is_open_ = true;
  just_opened_ = true;
  escape_guard_.reset();
}

void MapPropertiesDialog::setSidecarFile(MapPropertiesPanel::SidecarKind kind,
                                         std::string relative_path) {
  switch (kind) {
  case MapPropertiesPanel::SidecarKind::House:
    edit_.house_file = std::move(relative_path);
    break;
  case MapPropertiesPanel::SidecarKind::Spawn:
    edit_.spawn_file = std::move(relative_path);
    break;
  case MapPropertiesPanel::SidecarKind::Monster:
    edit_.monster_file = std::move(relative_path);
    break;
  case MapPropertiesPanel::SidecarKind::Npc:
    edit_.npc_file = std::move(relative_path);
    break;
  case MapPropertiesPanel::SidecarKind::Zone:
    edit_.zone_file = std::move(relative_path);
    break;
  case MapPropertiesPanel::SidecarKind::Waypoint:
    edit_.waypoint_file = std::move(relative_path);
    break;
  }
}

MapPropertiesDialog::Result
MapPropertiesDialog::render(bool modal_popup_open) {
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

  if (ImGui::Begin(windowTitle(), &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();

    if (!is_supported_) {
      ImGui::Spacing();
      ImGui::TextColored(SC::WarningText(), "%s", ICON_FA_TRIANGLE_EXCLAMATION);
      ImGui::SameLine();
      ImGui::TextWrapped("Map properties are not supported for SEC maps.");
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      constexpr const char *kCloseLabel = "Close";
      const float btn_w = Utils::computeClusterButtonWidth(
          {kCloseLabel}, Config::UI::MODAL_BUTTON_W);
      Utils::alignRightCluster(1u, btn_w);
      if (Utils::renderSubtleDismissButton(
              kCloseLabel, ImVec2(btn_w, ImGui::GetFrameHeight()))) {
        result = Result::Cancelled;
      }
      Utils::SetTooltipOnHover("Close window (Esc)");

      const bool esc_pressed =
          escape_guard_.consumeEscapeIfSafe(modal_popup_open);
      if (result == Result::None && esc_pressed) {
        result = Result::Cancelled;
      }
    } else {
      const float footer_h =
          ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
      const float content_h =
          std::max(180.0f, ImGui::GetContentRegionAvail().y - footer_h);

      if (!isFluidMappingChanged()) {
        remap_fluid_subtypes_ = false;
      }

      MapPropertiesPanel::RenderResult panel_res{};
      if (ImGui::BeginChild("##MapPropsContent", ImVec2(0.0f, content_h),
                            ImGuiChildFlags_None)) {
        const MapPropertiesPanel::RenderOptions panel_opts{
            .client_version = client_version_,
            .detected_fluid_mapping = detected_fluid_mapping_,
            .lock_workspace_intent = lock_workspace_intent_,
            .id_space_changed = isIdSpaceChanged(),
            .fluid_mapping_changed = isFluidMappingChanged(),
            .remap_fluid_subtypes = &remap_fluid_subtypes_,
            .has_existing_waypoint_sidecar =
                !baseline_edit_.waypoint_file.empty(),
            .browse_available = browse_available_,
        };
        panel_res = panel_.render(edit_, metadata_, panel_opts);
        if (panel_res.browse_requested.has_value()) {
          pending_browse_request_ = panel_res.browse_requested;
        }
      }
      ImGui::EndChild();

      if (!isFluidMappingChanged()) {
        remap_fluid_subtypes_ = false;
      }

      ImGui::Separator();
      ImGui::Spacing();

      const bool converted_copy_required = requiresConvertedCopy();
      result =
          renderDialogFooter(converted_copy_required, hasPendingChanges());

      const bool esc_pressed =
          escape_guard_.consumeEscapeIfSafe(modal_popup_open);
      if (result == Result::None) {
        if (esc_pressed) {
          result = Result::Cancelled;
        } else if (!modal_popup_open &&
                   ImGui::IsWindowFocused(
                       ImGuiFocusedFlags_RootAndChildWindows) &&
                   !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
          const bool enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                     ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
          if (enter_pressed &&
              (!panel_res.multiline_text_active || ImGui::GetIO().KeyCtrl)) {
            result = converted_copy_required ? Result::SaveConvertedCopy
                                             : Result::Confirmed;
          }
        }
      }
    }
  }
  ImGui::End();

  if (!modal_popup_open && !open_flag && result == Result::None) {
    result = Result::Cancelled;
  }

  if (result == Result::Confirmed || result == Result::Cancelled) {
    is_open_ = false;
    just_opened_ = false;
    escape_guard_.reset();
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
