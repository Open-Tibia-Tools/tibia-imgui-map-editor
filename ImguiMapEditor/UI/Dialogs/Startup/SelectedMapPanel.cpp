#include "SelectedMapPanel.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/MapFormatOptionsWidget.h"
#include <IconsFontAwesome6.h>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

std::string SelectedMapPanel::formatSummary(const SelectedMapInfo &info) {
  if (!info.format_summary.empty()) {
    return info.format_summary;
  }
  const Domain::MapFormatProfile profile = info.resolveFormatProfile();
  return MapFormatOptionsWidget::formatConciseSummary(profile, info.is_sec);
}

void SelectedMapPanel::render() {
  renderStartupCardHeader("Map Details");

  ImGui::BeginChild("##SelectedMapBody", ImVec2(0, 0), false);

  if (map_info_.valid) {
    if (beginStartupInfoTable("##MapDetailsTable")) {
      // Block 1: Identity (3 rows, aligned with Client Details)
      renderStartupInfoRow(ICON_FA_FILE, "Map Name", map_info_.name,
                           SC::TextPrimary());

      if (map_info_.client_version >= 700) {
        const std::string ver_str =
            std::format("Tibia {}.{:02}", map_info_.client_version / 100,
                        map_info_.client_version % 100);
        renderStartupInfoRow(ICON_FA_CODE_BRANCH, "Client Version", ver_str,
                             SC::TextPrimary());
      } else if (map_info_.client_version > 0) {
        renderStartupInfoRow(ICON_FA_CODE_BRANCH, "Client Version",
                             std::to_string(map_info_.client_version),
                             SC::TextPrimary());
      } else {
        renderStartupInfoRow(ICON_FA_CODE_BRANCH, "Client Version", "Unknown",
                             SC::MutedText());
      }

      if (map_info_.is_sec && map_info_.width == 0 && map_info_.height == 0) {
        renderStartupInfoRow(ICON_FA_RULER_COMBINED, "Dimensions",
                             "N/A (.sec)", SC::MutedText());
      } else {
        const std::string dims =
            std::format("{} x {} tiles", map_info_.width, map_info_.height);
        renderStartupInfoRow(ICON_FA_RULER_COMBINED, "Dimensions", dims,
                             SC::TextPrimary());
      }

      renderStartupInfoSeparator();

      // Block 2: Format summary & compatibility
      renderStartupInfoRow(ICON_FA_SERVER, "Format", formatSummary(map_info_),
                           SC::InfoText(), true);

      if (map_info_.is_sec) {
        renderStartupInfoRow(ICON_FA_FILE_CODE, "OTBM Version", "N/A (.sec)",
                             SC::MutedText());
      } else {
        const ImVec4 otbm_col =
            compat_.compare
                ? (compat_.otbm_match ? SC::SuccessText() : SC::DangerText())
                : SC::TextPrimary();
        renderStartupInfoRow(ICON_FA_FILE_CODE, "OTBM Version",
                             std::to_string(map_info_.displayOtbmVersion()),
                             otbm_col);
      }

      const ImVec4 major_col =
          compat_.compare
              ? (compat_.major_match ? SC::SuccessText() : SC::DangerText())
              : SC::TextPrimary();
      renderStartupInfoRow(ICON_FA_CUBES, "Items Major",
                           std::to_string(map_info_.items_major_version),
                           major_col);

      const ImVec4 minor_col =
          compat_.compare
              ? (compat_.minor_match ? SC::SuccessText() : SC::DangerText())
              : SC::TextPrimary();
      renderStartupInfoRow(ICON_FA_CUBE, "Items Minor",
                           std::to_string(map_info_.items_minor_version),
                           minor_col);

      renderStartupInfoSeparator();

      // Block 3: Auxiliary files & description
      if (!map_info_.house_file.empty()) {
        renderStartupInfoRow(ICON_FA_HOUSE, "House File", map_info_.house_file,
                             SC::TextPrimary());
      } else {
        renderStartupInfoRow(ICON_FA_HOUSE, "House File", "-", SC::MutedText());
      }

      const bool has_split_spawns =
          map_info_.spawn_mode.has_value()
              ? (*map_info_.spawn_mode ==
                 Domain::SpawnStorageMode::SplitMonsterNpc)
              : (!map_info_.npc_file.empty() ||
                 !map_info_.monster_file.empty());
      if (has_split_spawns) {
        const std::string &mon_file = !map_info_.monster_file.empty()
                                          ? map_info_.monster_file
                                          : map_info_.spawn_file;
        renderStartupInfoRow(ICON_FA_SKULL, "Monster Spawn",
                             !mon_file.empty() ? mon_file : "-",
                             !mon_file.empty() ? SC::TextPrimary()
                                               : SC::MutedText());

        renderStartupInfoRow(ICON_FA_USER, "NPC Spawn",
                             !map_info_.npc_file.empty() ? map_info_.npc_file
                                                         : "-",
                             !map_info_.npc_file.empty() ? SC::TextPrimary()
                                                         : SC::MutedText());
      } else {
        renderStartupInfoRow(ICON_FA_SKULL, "Spawn File",
                             !map_info_.spawn_file.empty()
                                 ? map_info_.spawn_file
                                 : "-",
                             !map_info_.spawn_file.empty() ? SC::TextPrimary()
                                                           : SC::MutedText());
      }

      if (!map_info_.zone_file.empty()) {
        renderStartupInfoRow(ICON_FA_LAYER_GROUP, "Zone File",
                             map_info_.zone_file, SC::TextPrimary());
      }

      if (!map_info_.is_sec) {
        renderStartupInfoRow(ICON_FA_FILE_ZIPPER, "Compression",
                             map_info_.is_compressed ? "GZIP" : "None",
                             map_info_.is_compressed ? SC::InfoText()
                                                     : SC::TextPrimary());
      }

      if (!map_info_.description.empty()) {
        renderStartupInfoRow(ICON_FA_FILE_LINES, "Description",
                             map_info_.description, SC::TextPrimary(), true);
      } else {
        renderStartupInfoRow(ICON_FA_FILE_LINES, "Description",
                             "No map description available.", SC::MutedText(),
                             true);
      }

      endStartupInfoTable();
    }
  } else if (!map_info_.description.empty()) {
    if (beginStartupInfoTable("##MapErrorTable")) {
      renderStartupInfoRow(ICON_FA_FILE, "Map Name", map_info_.name,
                           SC::TextPrimary());
      renderStartupInfoRow(ICON_FA_TRIANGLE_EXCLAMATION, "Error",
                           map_info_.description, SC::DangerText(), true);
      endStartupInfoTable();
    }
  } else {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select a map to view details");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
