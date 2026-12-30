#include "UI/Preferences/PreferencesSecondaryClientTab.h"

#include "Services/ClientVersionRegistry.h"
#include "Services/SecondaryClientData.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstddef>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <utility>

namespace MapEditor::UI {

namespace SC = SemanticColors;

void PreferencesSecondaryClientTab::refreshPresets() {
  presets_.clear();
  selected_preset_ = -1;
  if (!version_registry_) {
    return;
  }

  const std::string_view current_folder =
      ::MapEditor::Utils::stripSurroundingQuotes(folder_path_);
  const std::filesystem::path current_path =
      ::MapEditor::Utils::toUtf8Path(current_folder);
  const std::string current_key =
      current_path.empty() ? std::string{}
                           : ::MapEditor::Utils::pathComparisonKey(current_path);
  const auto data_root = version_registry_->getStoragePaths().getBundledDataDir();
  for (const auto *cv : version_registry_->getAllVersions()) {
    if (!cv || cv->getClientPath().empty()) {
      continue;
    }
    Preset preset;
    preset.index = cv->getIndex();
    preset.folder_path = cv->getClientPath();
    preset.files_valid = cv->validateFiles(data_root);
    const char *badge = preset.files_valid ? "Ready" : "Missing files";
    preset.label = cv->getVersion() > 0
                       ? std::format("{} ({}) [{}]", cv->getName(),
                                     cv->getVersion(), badge)
                       : std::format("{} [{}]", cv->getName(), badge);
    if (!current_key.empty() &&
        ::MapEditor::Utils::pathComparisonKey(preset.folder_path) ==
            current_key) {
      selected_preset_ = static_cast<int>(presets_.size());
    }
    presets_.push_back(std::move(preset));
  }
}

void PreferencesSecondaryClientTab::render() {
  ImGui::Spacing();

  ImGui::TextWrapped(
      "Load a secondary client to visualize items missing from your primary "
      "client. Items from the secondary client will render with a red tint.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  auto *sec_client = secondary_client_.get();
  if (sec_client && sec_client->isLoaded()) {
    renderLoadedState(*sec_client);
  } else {
    renderUnloadedState();
  }
}

void PreferencesSecondaryClientTab::renderLoadedState(
    Services::SecondaryClientData &sec_client) {
  const bool is_active = sec_client.isActive();

  if (is_active) {
    ImGui::TextColored(SC::SuccessText(),
                       ICON_FA_CHECK " Secondary Client Active");
  } else {
    ImGui::TextColored(SC::WarningText(),
                       ICON_FA_PAUSE " Secondary Client Loaded (Inactive)");
  }

  ImGui::Spacing();

  ImGui::TextWrapped(
      "Folder: %s",
      ::MapEditor::Utils::fromUtf8Path(sec_client.getFolderPath()).c_str());
  ImGui::Text("Version: %u.%02u", sec_client.getClientVersion() / 100,
              sec_client.getClientVersion() % 100);
  ImGui::Text("Items: %zu", sec_client.getItemCount());

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  bool active = is_active;
  if (ImGui::Checkbox("Active", &active)) {
    if (on_toggle_) {
      on_toggle_(active);
    }
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(When inactive, missing items show as placeholders)");

  ImGui::Spacing();

  if (is_active) {
    ImGui::TextUnformatted("Visual Settings:");

    float tint = sec_client.getTintIntensity();
    ImGui::SetNextItemWidth(200);
    if (ImGui::SliderFloat("Tint Intensity", &tint, 0.0f, 1.0f, "%.2f")) {
      sec_client.setTintIntensity(tint);
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && on_settings_changed_) {
      on_settings_changed_();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(Red overlay strength)");

    float alpha = sec_client.getAlphaMultiplier();
    ImGui::SetNextItemWidth(200);
    if (ImGui::SliderFloat("Opacity", &alpha, 0.3f, 1.0f, "%.2f")) {
      sec_client.setAlphaMultiplier(alpha);
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && on_settings_changed_) {
      on_settings_changed_();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(Item transparency)");

    ImGui::Spacing();
  }

  if (ImGui::Button(ICON_FA_TRASH " Unload Secondary Client", ImVec2(-1, 30))) {
    if (on_unload_) {
      on_unload_();
      error_message_.clear();
    }
  }
}

void PreferencesSecondaryClientTab::renderUnloadedState() {
  renderPresetSelector();
  renderFolderInput();
  renderLoadAction();
}

void PreferencesSecondaryClientTab::renderPresetSelector() {
  if (presets_.empty()) {
    return;
  }

  ImGui::TextUnformatted("Configured Client Profile:");
  const char *combo_preview =
      (selected_preset_ >= 0 &&
       selected_preset_ < static_cast<int>(presets_.size()))
          ? presets_[static_cast<size_t>(selected_preset_)].label.c_str()
          : "Custom Folder...";

  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::BeginCombo("##SecondaryClientPreset", combo_preview)) {
    for (size_t i = 0; i < presets_.size(); ++i) {
      ImGui::PushID(static_cast<int>(presets_[i].index));
      const bool is_sel = (selected_preset_ == static_cast<int>(i));
      const ImVec4 item_col =
          presets_[i].files_valid ? SC::SuccessText() : SC::WarningText();
      ImGui::PushStyleColor(ImGuiCol_Text, item_col);
      const std::string escaped_label =
          Utils::escapeImGuiLabel(presets_[i].label);
      if (ImGui::Selectable(escaped_label.c_str(), is_sel)) {
        selected_preset_ = static_cast<int>(i);
        folder_path_ = ::MapEditor::Utils::fromUtf8Path(presets_[i].folder_path);
        error_message_.clear();
      }
      ImGui::PopStyleColor();
      ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Selectable("Custom Folder...", selected_preset_ < 0)) {
      selected_preset_ = -1;
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "Select a configured client profile as secondary client");
  ImGui::Spacing();
}

void PreferencesSecondaryClientTab::renderFolderInput() {
  ImGui::TextWrapped(
      "Client Folder (containing Tibia.dat/Tibia.spr or Protobuf assets):");
  const float frame_h = ImGui::GetFrameHeight();
  ImGui::SetNextItemWidth(std::max(
      120.0f, ImGui::GetContentRegionAvail().x - frame_h -
                  ImGui::GetStyle().ItemSpacing.x));
  if (ImGui::InputText("##FolderPath", &folder_path_)) {
    selected_preset_ = -1;
  }
  Utils::SetTooltipOnHover(
      "Folder containing Tibia.dat/Tibia.spr or Protobuf assets");
  ImGui::SameLine();
  const bool browse_enabled = (file_dialog_service_ != nullptr);
  ImGui::BeginDisabled(!browse_enabled);
  if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseFolder",
                    ImVec2(frame_h, frame_h)) &&
      browse_enabled) {
    Core::OpenFolderDialogOptions opts;
    const std::string_view cleaned =
        ::MapEditor::Utils::stripSurroundingQuotes(folder_path_);
    if (!cleaned.empty()) {
      opts.default_directory = ::MapEditor::Utils::toUtf8Path(cleaned);
    }
    file_dialog_service_->showOpenFolderDialog(
        opts, file_dialog_owner_.token(),
        [this](const Core::FileDialogResult &res) {
          if (!dialog_open_) {
            return;
          }
          if (res.outcome == Core::FileDialogOutcome::Error) {
            error_message_ = res.error.empty() ? "Failed to open folder dialog."
                                               : res.error;
            return;
          }
          if (!res.isSelected()) {
            return;
          }
          folder_path_ = ::MapEditor::Utils::fromUtf8Path(res.firstPath());
          selected_preset_ = -1;
          error_message_.clear();
        });
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(browse_enabled, "Browse for custom client folder",
                          "File dialog service is unavailable");

  ImGui::TextWrapped(
      "Client version will be auto-detected from client files/signatures.");
  ImGui::Spacing();
}

void PreferencesSecondaryClientTab::renderLoadAction() {
  if (!error_message_.empty()) {
    (void)Widgets::renderFeedbackBanner({
        .severity = Core::UserFeedback::Severity::Error,
        .message = error_message_,
        .title = "Secondary Client Load Failed",
        .id = "##SecondaryClientErrorBanner",
    });
    ImGui::Spacing();
  }

  const std::string_view cleaned_path =
      ::MapEditor::Utils::stripSurroundingQuotes(folder_path_);
  const bool can_load =
      !cleaned_path.empty() && static_cast<bool>(on_load_secondary_);
  if (Utils::renderAccentButton(ICON_FA_DOWNLOAD " Load Secondary Client",
                                SC::INFO, ImVec2(-1.0f, 30.0f), !can_load)) {
    error_message_.clear();
    on_load_secondary_(::MapEditor::Utils::toUtf8Path(cleaned_path));
  }
  Utils::SetActionTooltip(
      can_load, "Load the selected secondary client folder",
      !on_load_secondary_
          ? "Secondary client loader is unavailable"
          : "Select a configured client or enter a client folder path first");
}

} // namespace MapEditor::UI
