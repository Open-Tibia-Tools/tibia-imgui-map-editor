#include "UI/Panels/MapPropertiesPanel.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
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
      constexpr float kVersionFieldW = 60.0f;
      constexpr float kVersionGap = 7.0f;
      const float ver_start_x = ImGui::GetCursorPosX();
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::TextColored(label_col, "OTBM");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ver_start_x + kVersionFieldW + kVersionGap);
        ImGui::TextColored(label_col, "Major");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ver_start_x + (kVersionFieldW + kVersionGap) * 2.0f);
        ImGui::TextColored(label_col, "Minor");
      }

      int otbm_ver = static_cast<int>(metadata.otbm_version);
      int items_major = static_cast<int>(metadata.items_major);
      int items_minor = static_cast<int>(metadata.items_minor);
      ImGui::SetNextItemWidth(kVersionFieldW);
      ImGui::InputInt("##otbm", &otbm_ver, 0, 0, ImGuiInputTextFlags_ReadOnly);
      ImGui::SameLine(0.0f, kVersionGap);
      ImGui::SetNextItemWidth(kVersionFieldW);
      ImGui::InputInt("##major", &items_major, 0, 0,
                      ImGuiInputTextFlags_ReadOnly);
      ImGui::SameLine(0.0f, kVersionGap);
      ImGui::SetNextItemWidth(kVersionFieldW);
      ImGui::InputInt("##minor", &items_minor, 0, 0,
                      ImGuiInputTextFlags_ReadOnly);
    }
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Size (read-only)
    ImGui::TextColored(label_col, ICON_FA_EXPAND " Map Size");
    ImGui::BeginDisabled();
    {
      constexpr float kSizeFieldW = 80.0f;
      constexpr float kSizeGap = 8.0f;
      const float size_start_x = ImGui::GetCursorPosX();
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::TextColored(label_col, "Width (X)");
        ImGui::SameLine();
        ImGui::SetCursorPosX(size_start_x + kSizeFieldW + kSizeGap);
        ImGui::TextColored(label_col, "Height (Y)");
      }

      int map_w = static_cast<int>(metadata.map_width);
      int map_h = static_cast<int>(metadata.map_height);
      ImGui::SetNextItemWidth(kSizeFieldW);
      ImGui::InputInt("##w", &map_w, 0, 0, ImGuiInputTextFlags_ReadOnly);
      ImGui::SameLine(0.0f, kSizeGap);
      ImGui::SetNextItemWidth(kSizeFieldW);
      ImGui::InputInt("##h", &map_h, 0, 0, ImGuiInputTextFlags_ReadOnly);
    }
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    constexpr std::array<const char *, 8> kLeftFormLabels = {
        "Spawn Format:", "Zone System:", "House File:", "Spawn File:",
        "Monster File:", "NPC File:",    "Zone File:",  "Waypoint File:",
    };
    float max_form_label_w = 0.0f;
    for (const char *lbl : kLeftFormLabels) {
      max_form_label_w = std::max(max_form_label_w, ImGui::CalcTextSize(lbl).x);
    }
    const float form_label_w =
        std::max(104.0f, std::ceil(max_form_label_w + spacing));

    auto alignFormRow = [&](const char *field_label) {
      const float row_start_x = ImGui::GetCursorPosX();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(field_label);
      ImGui::SameLine();
      ImGui::SetCursorPosX(
          std::max(ImGui::GetCursorPosX(), row_start_x + form_label_w));
      ImGui::SetNextItemWidth(-FLT_MIN);
    };

    // Format profile (read-only)
    ImGui::TextColored(label_col, ICON_FA_SLIDERS " Format Profile");
    ImGui::BeginDisabled();
    alignFormRow("Spawn Format:");
    ImGui::InputText("##spawnfmt", &spawn_fmt, ImGuiInputTextFlags_ReadOnly);

    alignFormRow("Zone System:");
    ImGui::InputText("##zonesys", &zone_sys, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // External sidecar files (editable)
    ImGui::TextColored(label_col, ICON_FA_LINK " External Files");

    auto renderSidecarField = [&](const char *field_label, const char *id,
                                  std::string &value, const char *tooltip) {
      alignFormRow(field_label);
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
