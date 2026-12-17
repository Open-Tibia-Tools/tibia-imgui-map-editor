#include "SelectedMapPanel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void SelectedMapPanel::render() {
  // Panel header
  ImGui::TextColored(SC::TextPrimary(),
                     ICON_FA_CIRCLE_INFO " Selected map information");
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  ImGui::BeginChild("##SelectedMapBody", ImVec2(0, 0), false);

  if (map_info_.valid) {
    // Map Name
    ImGui::TextColored(SC::TextDim(), ICON_FA_FILE " Map Name");
    ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.name.c_str());
    ImGui::Spacing();

    // Client Version
    ImGui::TextColored(SC::TextDim(), ICON_FA_CODE_BRANCH " Client Version");
    if (map_info_.client_version >= 700) {
      ImGui::TextColored(SC::TextPrimary(), "%u.%02u", map_info_.client_version / 100,
                         map_info_.client_version % 100);
    } else if (map_info_.client_version > 0) {
      ImGui::TextColored(SC::TextPrimary(), "%u", map_info_.client_version);
    } else {
      ImGui::TextColored(SC::TextDim(), "Unknown");
    }
    ImGui::Spacing();

    // Dimensions
    ImGui::TextColored(SC::TextDim(), ICON_FA_RULER_COMBINED " Dimensions");
    ImGui::TextColored(SC::TextPrimary(), "%u x %u tiles", map_info_.width,
                       map_info_.height);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // OTBM Version (display 1..5)
    ImGui::TextColored(SC::TextDim(), ICON_FA_FILE_CODE " OTBM Version");
    if (map_info_.is_sec) {
      ImGui::TextColored(SC::TextDim(), "N/A (.sec)");
    } else {
      ImGui::TextColored(SC::TextPrimary(), "%u", map_info_.displayOtbmVersion());
    }
    ImGui::Spacing();

    // Items Major Version
    ImGui::TextColored(SC::TextDim(), ICON_FA_CUBES " Items Major Version");
    ImGui::TextColored(SC::TextPrimary(), "%u", map_info_.items_major_version);
    ImGui::Spacing();

    // Items Minor Version
    ImGui::TextColored(SC::TextDim(), ICON_FA_CUBE " Items Minor Version");
    ImGui::TextColored(SC::TextPrimary(), "%u", map_info_.items_minor_version);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // House File
    ImGui::TextColored(SC::TextDim(), ICON_FA_HOUSE " House File");
    if (!map_info_.house_file.empty()) {
      ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.house_file.c_str());
    } else {
      ImGui::TextColored(SC::TextDim(), "(Not set)");
    }
    ImGui::Spacing();

    if (map_info_.otbm_version == 4) {
      const std::string &mon_file = !map_info_.monster_file.empty()
                                        ? map_info_.monster_file
                                        : map_info_.spawn_file;
      ImGui::TextColored(SC::TextDim(), ICON_FA_SKULL " Monster Spawn");
      if (!mon_file.empty()) {
        ImGui::TextColored(SC::TextPrimary(), "%s", mon_file.c_str());
      } else {
        ImGui::TextColored(SC::TextDim(), "(Not set)");
      }
      ImGui::Spacing();

      ImGui::TextColored(SC::TextDim(), ICON_FA_USER " NPC Spawn");
      if (!map_info_.npc_file.empty()) {
        ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.npc_file.c_str());
      } else {
        ImGui::TextColored(SC::TextDim(), "(Not set)");
      }
      ImGui::Spacing();

      ImGui::TextColored(SC::TextDim(), ICON_FA_LAYER_GROUP " Zone File");
      if (!map_info_.zone_file.empty()) {
        ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.zone_file.c_str());
      } else {
        ImGui::TextColored(SC::TextDim(), "(Not set)");
      }
      ImGui::Spacing();
    } else {
      ImGui::TextColored(SC::TextDim(), ICON_FA_SKULL " Spawn File");
      if (!map_info_.spawn_file.empty()) {
        ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.spawn_file.c_str());
      } else {
        ImGui::TextColored(SC::TextDim(), "(Not set)");
      }
      ImGui::Spacing();
    }

    if (!map_info_.is_sec) {
      ImGui::TextColored(SC::TextDim(), ICON_FA_FILE_ZIPPER " Compression");
      ImGui::TextColored(map_info_.is_compressed ? SC::INFO : SC::TextPrimary(),
                         "%s", map_info_.is_compressed ? "GZIP" : "None");
      ImGui::Spacing();
    }

    // Description
    ImGui::TextColored(SC::TextDim(), ICON_FA_FILE_LINES " Description");
    if (!map_info_.description.empty()) {
      ImGui::TextWrapped("%s", map_info_.description.c_str());
    } else {
      ImGui::TextColored(SC::TextDim(), "(No description)");
    }
  } else if (!map_info_.description.empty()) {
    ImGui::TextColored(SC::TextDim(), ICON_FA_FILE " Map Name");
    ImGui::TextColored(SC::TextPrimary(), "%s", map_info_.name.c_str());
    ImGui::Spacing();
    ImGui::TextColored(SC::DANGER, ICON_FA_TRIANGLE_EXCLAMATION " Error");
    ImGui::TextWrapped("%s", map_info_.description.c_str());
  } else {
    ImGui::Spacing();
    ImGui::TextColored(SC::TextDim(),
                       "Select a map to view details");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
