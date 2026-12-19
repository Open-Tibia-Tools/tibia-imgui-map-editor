#include "ClientInfoPanel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void ClientInfoPanel::render() {
  // Panel header
  ImGui::TextColored(SC::HeaderText(), "Client information");
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  ImGui::BeginChild("##ClientInfoBody", ImVec2(0, 0), false);

  if (client_info_.version > 0) {
    // Client Name
    ImGui::TextColored(SC::MutedText(), ICON_FA_TAG " Client Name");
    if (!client_info_.client_name.empty()) {
      ImGui::TextColored(SC::TextPrimary(), "%s", client_info_.client_name.c_str());
    } else {
      ImGui::TextColored(SC::TextPrimary(), "%s",
                         client_info_.version_string.c_str());
    }
    ImGui::Spacing();

    // Client Version
    ImGui::TextColored(SC::MutedText(), ICON_FA_CODE_BRANCH " Client Version");
    ImGui::TextColored(SC::TextPrimary(), "%s", client_info_.version_string.c_str());
    ImGui::Spacing();

    // Data Directory
    ImGui::TextColored(SC::MutedText(), ICON_FA_FOLDER " Data Directory");
    if (!client_info_.data_directory.empty()) {
      ImGui::TextColored(SC::TextPrimary(), "%s",
                         client_info_.data_directory.c_str());
    } else {
      ImGui::TextColored(SC::MutedText(), "(Not set)");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Only highlight OTBM/Major/Minor mismatches when a valid non-SEC map is selected
    const bool compare_with_map = map_info_.valid && !map_info_.is_sec;
    const bool proto_v5_compatible =
        compare_with_map && client_info_.signatures_match &&
        map_info_.otbm_version == 4u &&
        ((map_info_.items_major_version == 0u &&
          map_info_.items_minor_version == 0u) ||
         (map_info_.items_major_version == 4u &&
          map_info_.items_minor_version == 4u));

    // OTBM Version (compare with map; display 1..5)
    const bool otbm_match = (client_info_.otbm_version == map_info_.otbm_version);
    const uint32_t display_otbm = client_info_.otbm_version <= 4
                                      ? client_info_.otbm_version + 1
                                      : client_info_.otbm_version;
    ImGui::TextColored(SC::MutedText(), ICON_FA_FILE_CODE " OTBM Version");
    const ImVec4 otbm_col = !compare_with_map
                                ? SC::TextPrimary()
                                : (otbm_match ? SC::SuccessText() : SC::DangerText());
    ImGui::TextColored(otbm_col, "%u", display_otbm);
    ImGui::Spacing();

    // Items Major Version
    const bool major_match =
        proto_v5_compatible ||
        (client_info_.items_major_version == map_info_.items_major_version);
    ImGui::TextColored(SC::MutedText(), ICON_FA_CUBES " Items Major Version");
    const ImVec4 major_col = !compare_with_map
                                 ? SC::TextPrimary()
                                 : (major_match ? SC::SuccessText() : SC::DangerText());
    ImGui::TextColored(major_col, "%u", client_info_.items_major_version);
    ImGui::Spacing();

    // Items Minor Version
    const bool minor_match =
        proto_v5_compatible ||
        (client_info_.items_minor_version == map_info_.items_minor_version);
    ImGui::TextColored(SC::MutedText(), ICON_FA_CUBE " Items Minor Version");
    const ImVec4 minor_col = !compare_with_map
                                 ? SC::TextPrimary()
                                 : (minor_match ? SC::SuccessText() : SC::DangerText());
    ImGui::TextColored(minor_col, "%u", client_info_.items_minor_version);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // DAT Signature
    ImGui::TextColored(SC::MutedText(), ICON_FA_FINGERPRINT " DAT Signature");
    if (!client_info_.dat_signature.empty()) {
      ImGui::TextColored(SC::TextPrimary(), "%s", client_info_.dat_signature.c_str());
    } else {
      ImGui::TextColored(SC::MutedText(), "(Unknown)");
    }
    ImGui::Spacing();

    // SPR Signature
    ImGui::TextColored(SC::MutedText(), ICON_FA_IMAGE " SPR Signature");
    if (!client_info_.spr_signature.empty()) {
      ImGui::TextColored(SC::TextPrimary(), "%s", client_info_.spr_signature.c_str());
    } else {
      ImGui::TextColored(SC::MutedText(), "(Unknown)");
    }
    ImGui::Spacing();

    // Description
    ImGui::TextColored(SC::MutedText(), ICON_FA_FILE_LINES " Description");
    if (!client_info_.description.empty()) {
      ImGui::TextWrapped("%s", client_info_.description.c_str());
    } else {
      ImGui::TextColored(SC::MutedText(), "(No description)");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Status
    ImGui::TextColored(SC::MutedText(), ICON_FA_CIRCLE_CHECK " Status");
    const ImVec4 status_col =
        client_info_.signatures_match ? SC::SuccessText() : SC::WarningText();
    ImGui::TextColored(status_col, "%s", client_info_.status.c_str());

    // Signature mismatch warning
    if (signature_mismatch_) {
      ImGui::Spacing();
      ImGui::PushStyleColor(ImGuiCol_Text, SC::WarningText());
      ImGui::TextWrapped(ICON_FA_TRIANGLE_EXCLAMATION " %s",
                         signature_mismatch_message_.c_str());
      ImGui::PopStyleColor();
    }

    // Client not configured warning
    if (client_not_configured_) {
      ImGui::Spacing();
      ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
      ImGui::TextWrapped(
          ICON_FA_TRIANGLE_EXCLAMATION
          " Client not configured. Use 'Client Config' to add the "
          "client data path.");
      ImGui::PopStyleColor();
    }
  } else {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select a client to view info");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
