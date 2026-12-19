#include "ClientInfoPanel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <imgui.h>
#include <string>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void ClientInfoPanel::render() {
  renderStartupCardHeader("Client Details");

  ImGui::BeginChild("##ClientInfoBody", ImVec2(0, 0), false);

  if (client_info_.version > 0) {
    const StartupCompatibilityFlags compat =
        has_explicit_compat_
            ? compat_
            : computeStartupCompatibility(map_info_, client_info_);

    if (beginStartupInfoTable("##ClientDetailsTable")) {
      // Block 1: Identity (3 rows, aligned with Map Details)
      const std::string &display_name = !client_info_.client_name.empty()
                                            ? client_info_.client_name
                                            : client_info_.version_string;
      renderStartupInfoRow(ICON_FA_TAG, "Client Name", display_name,
                           SC::TextPrimary());
      renderStartupInfoRow(ICON_FA_CODE_BRANCH, "Client Version",
                           client_info_.version_string, SC::TextPrimary());
      renderStartupInfoRow(ICON_FA_FOLDER, "Data Directory",
                           !client_info_.data_directory.empty()
                               ? client_info_.data_directory
                               : "-",
                           !client_info_.data_directory.empty()
                               ? SC::TextPrimary()
                               : SC::MutedText());

      renderStartupInfoSeparator();

      // Block 2: Compatibility (3 rows, aligned and colored symmetrically)
      const uint32_t fallback_otbm = client_info_.otbm_version <= 4u
                                         ? (client_info_.otbm_version + 1u)
                                         : client_info_.otbm_version;
      const std::string otbm_str =
          !client_info_.supported_otbm_versions.empty()
              ? client_info_.supported_otbm_versions
              : std::to_string(fallback_otbm);
      const ImVec4 otbm_col =
          compat.compare
              ? (compat.otbm_match ? SC::SuccessText() : SC::DangerText())
              : SC::TextPrimary();
      renderStartupInfoRow(ICON_FA_FILE_CODE, "OTBM Version", otbm_str,
                           otbm_col);

      const ImVec4 major_col =
          compat.compare
              ? (compat.major_match ? SC::SuccessText() : SC::DangerText())
              : SC::TextPrimary();
      renderStartupInfoRow(ICON_FA_CUBES, "Items Major",
                           std::to_string(client_info_.items_major_version),
                           major_col);

      const ImVec4 minor_col =
          compat.compare
              ? (compat.minor_match ? SC::SuccessText() : SC::DangerText())
              : SC::TextPrimary();
      renderStartupInfoRow(ICON_FA_CUBE, "Items Minor",
                           std::to_string(client_info_.items_minor_version),
                           minor_col);

      renderStartupInfoSeparator();

      // Block 3: Client config & signatures
      renderStartupInfoRow(ICON_FA_GEAR, "Config Type",
                           !client_info_.config_type.empty()
                               ? client_info_.config_type
                               : "-",
                           !client_info_.config_type.empty() ? SC::TextPrimary()
                                                             : SC::MutedText());
      renderStartupInfoRow(ICON_FA_FINGERPRINT, "DAT Signature",
                           !client_info_.dat_signature.empty()
                               ? client_info_.dat_signature
                               : "-",
                           !client_info_.dat_signature.empty()
                               ? SC::TextPrimary()
                               : SC::MutedText());
      renderStartupInfoRow(ICON_FA_IMAGE, "SPR Signature",
                           !client_info_.spr_signature.empty()
                               ? client_info_.spr_signature
                               : "-",
                           !client_info_.spr_signature.empty()
                               ? SC::TextPrimary()
                               : SC::MutedText());
      renderStartupInfoRow(ICON_FA_FILE_LINES, "Description",
                           !client_info_.description.empty()
                               ? client_info_.description
                               : "-",
                           !client_info_.description.empty() ? SC::TextPrimary()
                                                             : SC::MutedText(),
                           true);

      endStartupInfoTable();
    }

    // Actionable error only (routine status lives in the footer)
    if (client_not_configured_) {
      ImGui::Spacing();
      ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextUnformatted(
          ICON_FA_TRIANGLE_EXCLAMATION
          " Client not configured. Use 'Client Config' to set the client data "
          "path.");
      ImGui::PopTextWrapPos();
      ImGui::PopStyleColor();
    }
  } else {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select a client to view details");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
