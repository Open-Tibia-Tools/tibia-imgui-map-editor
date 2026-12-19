#include "MapCompatibilityPopup.h"
#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void MapCompatibilityPopup::show(const MapCompatibilityResult &compat,
                                 const std::filesystem::path &map_path) {
  compat_info_ = compat;
  map_path_ = map_path;
  is_open_ = true;
  result_ = Result::None;
}

MapCompatibilityPopup::Result MapCompatibilityPopup::consumeResult() {
  auto r = result_;
  result_ = Result::None;
  return r;
}

void MapCompatibilityPopup::render() {
  if (!is_open_)
    return;

  ImGui::OpenPopup("Map Compatibility Warning");

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(540, 0), ImGuiCond_Always);

  if (ImGui::BeginPopupModal("Map Compatibility Warning", &is_open_,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    // Warning icon and title
    ImGui::TextColored(SC::WarningText(),
                       ICON_FA_TRIANGLE_EXCLAMATION " Version Mismatch");
    ImGui::Separator();
    ImGui::Spacing();

    // Map info
    ImGui::TextWrapped("Map: %s", map_path_.filename().string().c_str());
    ImGui::Text("Map requires: Items %u.%u", compat_info_.map_items_major,
                compat_info_.map_items_minor);

    ImGui::Spacing();

    // Client info
    ImGui::Text("Loaded client: %u", compat_info_.client_version);
    ImGui::Text("Client provides: Items %u.%u", compat_info_.client_items_major,
                compat_info_.client_items_minor);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Warning message
    ImGui::TextWrapped("This map was created for a different client version. "
                       "Loading it with the current client may cause items "
                       "to display incorrectly or be missing.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Responsive button widths derived from text + padding (CTA-first order)
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
    const char *switch_label = ICON_FA_SLIDERS " Configure / Switch Client";
    const char *force_label = ICON_FA_BOLT " Force Load";
    const char *cancel_label = ICON_FA_XMARK " Cancel";

    const float switch_w =
        std::max(180.0f, ImGui::CalcTextSize(switch_label).x + pad_x);
    const float force_w =
        std::max(120.0f, ImGui::CalcTextSize(force_label).x + pad_x);
    const float cancel_w =
        std::max(100.0f, ImGui::CalcTextSize(cancel_label).x + pad_x);
    const float spacing = style.ItemSpacing.x;
    const float total_width = switch_w + force_w + cancel_w + spacing * 2.0f;
    const float offset =
        std::max(0.0f, (ImGui::GetContentRegionAvail().x - total_width) * 0.5f);

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);

    // Configure / Switch Client button - primary CTA first
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(switch_label, ImVec2(switch_w, 0))) {
      result_ = Result::LoadWithNewClient;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor(4);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Open Client Configuration to configure or switch to a matching client");
    }

    ImGui::SameLine();

    // Force load button - secondary warning accent with WCAG-adaptive text
    ImGui::PushStyleColor(ImGuiCol_Button, SC::WARNING);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::WARNING));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::WARNING));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::WARNING));
    if (ImGui::Button(force_label, ImVec2(force_w, 0))) {
      result_ = Result::ForceLoad;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor(4);

    ImGui::SameLine();

    // Cancel button - neutral dismissal last
    if (ImGui::Button(cancel_label, ImVec2(cancel_w, 0))) {
      result_ = Result::Cancel;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() &&
        ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      result_ = Result::Cancel;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
  }

  // Handle close via X button
  if (!is_open_) {
    if (result_ == Result::None) {
      result_ = Result::Cancel;
    }
  }
}

} // namespace UI
} // namespace MapEditor
