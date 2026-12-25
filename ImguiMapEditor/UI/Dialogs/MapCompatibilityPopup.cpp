#include "MapCompatibilityPopup.h"
#include "UI/Core/Theme.h"
#include "Utils/PathUtf8.h"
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
    const auto spawnLabel = [](Domain::SpawnStorageMode mode) {
      return mode == Domain::SpawnStorageMode::SplitMonsterNpc
                 ? "Split (-monster.xml + -npc.xml)"
                 : "Unified (-spawn.xml)";
    };
    const auto zoneLabel = [](const std::string &id) {
      if (id.empty()) return std::string("None");
      if (id == Domain::ZoneSystems::kCanary) return std::string("Canary");
      if (id == Domain::ZoneSystems::kTfs) return std::string("TFS");
      return id;
    };

    const bool intent_mismatch = compat_info_.intent_mismatch;
    ImGui::TextColored(SC::WarningText(), "%s %s", ICON_FA_TRIANGLE_EXCLAMATION,
                       intent_mismatch ? "Workspace Mapping Intent Mismatch"
                                       : "Version Mismatch");
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextWrapped("Map: %s",
                       Utils::fromUtf8Path(map_path_.filename()).c_str());
    if (intent_mismatch) {
      ImGui::Spacing();
      ImGui::Text("Active workspace - Spawn: %s | Zones: %s",
                  spawnLabel(compat_info_.expected_spawn_mode),
                  zoneLabel(compat_info_.expected_zone_system).c_str());
      ImGui::Text("Incoming map     - Spawn: %s | Zones: %s",
                  spawnLabel(compat_info_.incoming_spawn_mode),
                  zoneLabel(compat_info_.incoming_zone_system).c_str());
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("All open maps in the workspace must share compatible "
                         "spawn storage and zone system settings. Close all open "
                         "maps and switch client to change mapping intent.");
    } else {
      ImGui::Text("Map requires: Items %u.%u", compat_info_.map_items_major,
                  compat_info_.map_items_minor);
      ImGui::Spacing();
      ImGui::Text("Loaded client: %u", compat_info_.client_version);
      ImGui::Text("Client provides: Items %u.%u", compat_info_.client_items_major,
                  compat_info_.client_items_minor);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("This map was created for a different client version. "
                         "Loading it with the current client may cause items "
                         "to display incorrectly or be missing.");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Pattern A: right-aligned cluster with uniform sibling widths, Cancel last
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
    const char *switch_label = intent_mismatch
                                   ? ICON_FA_SLIDERS " Close All & Switch Client"
                                   : ICON_FA_SLIDERS " Configure / Switch Client";
    const char *force_label = ICON_FA_BOLT " Force Load";
    const char *cancel_label = ICON_FA_XMARK " Cancel";

    float button_w = std::max(ImGui::CalcTextSize(switch_label).x,
                              ImGui::CalcTextSize(cancel_label).x);
    if (!intent_mismatch) {
      button_w = std::max(button_w, ImGui::CalcTextSize(force_label).x);
    }
    button_w = std::max(120.0f, button_w + pad_x);
    const int btn_count = intent_mismatch ? 2 : 3;
    const float spacing = style.ItemSpacing.x;
    const float total_width =
        button_w * static_cast<float>(btn_count) +
        spacing * static_cast<float>(btn_count - 1);
    const float offset = std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);

    // Primary CTA
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(switch_label, ImVec2(button_w, 0))) {
      result_ = Result::LoadWithNewClient;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor(4);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "%s",
          intent_mismatch
              ? "Close all open maps and return to Startup to select a different client/intent"
              : "Open Client Configuration to configure or switch to a matching client");
    }

    if (!intent_mismatch) {
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Button, SC::WARNING);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::WARNING));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::WARNING));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::WARNING));
      if (ImGui::Button(force_label, ImVec2(button_w, 0))) {
        result_ = Result::ForceLoad;
        is_open_ = false;
        ImGui::CloseCurrentPopup();
      }
      ImGui::PopStyleColor(4);
    }

    ImGui::SameLine();

    // Neutral dismissal last on the right
    if (ImGui::Button(cancel_label, ImVec2(button_w, 0))) {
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
