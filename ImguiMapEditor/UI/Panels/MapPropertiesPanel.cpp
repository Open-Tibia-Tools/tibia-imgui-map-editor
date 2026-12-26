#include "UI/Panels/MapPropertiesPanel.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

MapPropertiesPanel::RenderResult MapPropertiesPanel::render(
    Services::Properties::MapPropertyEdit &edit,
    const Services::Properties::MapMetadataSummary &metadata) const {
  Typography::ScopedFont body_font(Typography::Role::Body);
  RenderResult res{};

  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float right_w = std::max(180.0f, avail.x * RIGHT_RATIO - spacing * 0.5f);
  const float left_w = std::max(240.0f, avail.x - right_w - spacing);
  const ImVec4 label_col = SC::TextDim();

  // =========================================================
  // LEFT COLUMN - Read-only metadata + editable sidecar files
  // =========================================================
  if (ImGui::BeginChild("##MapPropsLeft", ImVec2(left_w, avail.y),
                        ImGuiChildFlags_Borders)) {
    std::string map_name = metadata.map_name;
    std::string client_ver = metadata.client_version_name;
    std::string spawn_fmt = metadata.spawn_format_label;
    std::string zone_sys = metadata.zone_system_label;

    ImGui::TextColored(label_col, ICON_FA_FILE " Map Name");
    ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##mapname", &map_name, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();
    ImGui::Spacing();

    ImGui::TextColored(label_col, ICON_FA_CODE_BRANCH " Client Version");
    ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##clientver", &client_ver, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();
    ImGui::Spacing();

    // Version details (read-only)
    ImGui::BeginDisabled();
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(label_col, "OTBM");
      ImGui::SameLine(72.0f);
      ImGui::TextColored(label_col, "Major");
      ImGui::SameLine(144.0f);
      ImGui::TextColored(label_col, "Minor");
    }

    constexpr float kVersionFieldW = 60.0f;
    int otbm_ver = static_cast<int>(metadata.otbm_version);
    int items_major = static_cast<int>(metadata.items_major);
    int items_minor = static_cast<int>(metadata.items_minor);
    ImGui::SetNextItemWidth(kVersionFieldW);
    ImGui::InputInt("##otbm", &otbm_ver, 0, 0, ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine(0.0f, 7.0f);
    ImGui::SetNextItemWidth(kVersionFieldW);
    ImGui::InputInt("##major", &items_major, 0, 0,
                    ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine(0.0f, 7.0f);
    ImGui::SetNextItemWidth(kVersionFieldW);
    ImGui::InputInt("##minor", &items_minor, 0, 0,
                    ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Size (read-only)
    ImGui::BeginDisabled();
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(label_col, "Size");
      ImGui::SameLine(90.0f);
      ImGui::TextColored(label_col, "X");
      ImGui::SameLine(175.0f);
      ImGui::TextColored(label_col, "Y");
    }

    int map_w = static_cast<int>(metadata.map_width);
    int map_h = static_cast<int>(metadata.map_height);
    ImGui::SetNextItemWidth(80.0f);
    ImGui::InputInt("##w", &map_w, 0, 0, ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(80.0f);
    ImGui::InputInt("##h", &map_h, 0, 0, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Format profile (read-only)
    ImGui::TextColored(label_col, ICON_FA_SLIDERS " Format Profile");
    ImGui::BeginDisabled();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Spawn Format:");
    ImGui::SameLine(112.0f);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##spawnfmt", &spawn_fmt, ImGuiInputTextFlags_ReadOnly);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Zone System:");
    ImGui::SameLine(112.0f);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##zonesys", &zone_sys, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // External sidecar files (editable)
    ImGui::TextColored(label_col, ICON_FA_LINK " External Files");

    auto renderSidecarField = [&](const char *field_label, const char *id,
                                  std::string &value, const char *tooltip) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(field_label);
      ImGui::SameLine(112.0f);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::InputText(id, &value)) {
        res.changed = true;
      }
      Utils::SetTooltipOnHover(tooltip);
    };

    renderSidecarField(
        "House File:", "##housefile", edit.house_file,
        "External XML file for house data (e.g., map-house.xml)");
    renderSidecarField(
        "Spawn File:", "##spawnfile", edit.spawn_file,
        "External XML file for Unified spawns (e.g., map-spawn.xml)");
    renderSidecarField(
        "Monster File:", "##monsterfile", edit.monster_file,
        "External XML file for Split monster spawns (e.g., map-monster.xml)");
    renderSidecarField(
        "NPC File:", "##npcfile", edit.npc_file,
        "External XML file for Split NPC spawns (e.g., map-npc.xml)");
    renderSidecarField(
        "Zone File:", "##zonefile", edit.zone_file,
        "External XML file for Canary zones (e.g., map-zones.xml)");
    renderSidecarField(
        "Waypoint File:", "##waypointfile", edit.waypoint_file,
        "External XML file for waypoints (e.g., map-waypoint.xml)");
  }
  ImGui::EndChild();

  ImGui::SameLine();

  // =========================================================
  // RIGHT COLUMN - Primary Map Description
  // =========================================================
  if (ImGui::BeginChild("##MapPropsRight", ImVec2(right_w, avail.y),
                        ImGuiChildFlags_Borders)) {
    ImGui::TextColored(label_col, ICON_FA_FILE_LINES " Description");
    ImGui::Spacing();
    const float desc_h = std::max(80.0f, ImGui::GetContentRegionAvail().y - 1.0f);
    if (ImGui::InputTextMultiline("##desc", &edit.description,
                                  ImVec2(-FLT_MIN, desc_h),
                                  ImGuiInputTextFlags_None)) {
      res.changed = true;
    }
    res.multiline_text_active = ImGui::IsItemActive();
  }
  ImGui::EndChild();

  return res;
}

} // namespace UI
} // namespace MapEditor
