// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "../Utils/StringCopy.h"
#include "../ext/imhotkey/imHotKey.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/HotkeyRegistry.h"
#include "Services/OtbmSettings.h"
#include "Services/SecondaryClientData.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <glad/glad.h>
#include <imgui.h>
#include <iterator>
#include <nfd.hpp>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

bool saveHotkeysToFile(const Domain::HotkeyBindingMap &bindings) {
  return Services::HotkeyRegistry::saveToUserConfig(bindings);
}

void PreferencesDialog::show() {
  should_open_ = true;
  refreshSecondaryPresets();
}

void PreferencesDialog::refreshSecondaryPresets() {
  secondary_presets_.clear();
  selected_secondary_preset_ = -1;
  if (!version_registry_) {
    return;
  }

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  for (const auto *cv : version_registry_->getAllVersions()) {
    if (!cv || cv->getClientPath().empty()) {
      continue;
    }
    SecondaryClientPreset preset;
    preset.index = cv->getIndex();
    preset.folder_path = cv->getClientPath();
    preset.files_valid = cv->validateFiles(data_root);
    const char *badge = preset.files_valid ? "Ready" : "Missing files";
    preset.label = cv->getVersion() > 0
                       ? std::format("{} ({}) [{}]", cv->getName(),
                                     cv->getVersion(), badge)
                       : std::format("{} [{}]", cv->getName(), badge);
    if (secondary_folder_path_[0] != '\0' &&
        preset.folder_path == std::filesystem::path(secondary_folder_path_)) {
      selected_secondary_preset_ = static_cast<int>(secondary_presets_.size());
    }
    secondary_presets_.push_back(std::move(preset));
  }
}

PreferencesDialog::Result PreferencesDialog::render() {
  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup("Preferences###PreferencesDialog");
    should_open_ = false;
    is_open_ = true;
  }

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(640, 500), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(540, 420),
                                      ImVec2(FLT_MAX, FLT_MAX));

  if (ImGui::BeginPopupModal("Preferences###PreferencesDialog", &is_open_, 0)) {
    const ImGuiStyle &style = ImGui::GetStyle();
    bool opened_client_config = false;

    // Header bar with quick "Manage Clients..." trigger
    {
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::HeaderText(), ICON_FA_GEAR " Preferences");

      const char *manage_label = ICON_FA_SLIDERS " Manage Clients...";
      const float manage_w =
          ImGui::CalcTextSize(manage_label).x + style.FramePadding.x * 2.0f + 8.0f;
      ImGui::SameLine(std::max(
          0.0f, ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - manage_w));
      ImGui::BeginDisabled(!on_open_client_config_);
      if (ImGui::Button(manage_label, ImVec2(manage_w, 0))) {
        opened_client_config = true;
      }
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            on_open_client_config_
                ? "Open Client Configuration to add, edit, or test client profiles"
                : "Client Configuration is unavailable");
      }
      ImGui::Separator();
      ImGui::Spacing();
    }

    const float footer_height =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;

    // Tab bar for active preference categories
    if (ImGui::BeginTabBar("PreferencesTabs")) {
      if (ImGui::BeginTabItem(ICON_FA_PEN " Editor")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsEditorBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderEditorTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_KEYBOARD " Hotkeys")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsHotkeysBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderHotkeysTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_FILE " OTBM")) {
        renderOtbmTab();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_CLONE " Secondary Client")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsSecondaryBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderSecondaryClientTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }

    // Pinned footer (rendered cleanly below scrollable tab body; OTBM draws its own)
    if (!otbm_tab_active_) {
      ImGui::Separator();
      ImGui::Spacing();
      const float button_width = 110.0f;
      ImGui::SetCursorPosX(
          ImGui::GetCursorPosX() +
          std::max(0.0f, (ImGui::GetContentRegionAvail().x - button_width) * 0.5f));
      if (ImGui::Button(ICON_FA_CHECK " Close", ImVec2(button_width, 0))) {
        result = Result::Closed;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      }
    }

    if (opened_client_config) {
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    } else if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
               !ImGui::IsAnyItemActive() &&
               !ImGui::IsPopupOpen("HotKeys Editor") &&
               ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    otbm_tab_active_ = false;

    ImGui::EndPopup();

    if (opened_client_config && on_open_client_config_) {
      on_open_client_config_();
    }
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Closed;
  }

  return result;
}

void PreferencesDialog::renderEditorTab() {
  ImGui::Spacing();

  // === Theme ===
  if (ImGui::CollapsingHeader(ICON_FA_PALETTE " Theme",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();

    float combo_width = 220.0f;
    ImGui::TextUnformatted("Select Theme");

    const char *current_name = theme_ptr_ ? GetThemeName(*theme_ptr_) : "Select Theme";
    ImGui::SetNextItemWidth(combo_width);
    if (ImGui::BeginCombo("##ThemeCombo", current_name)) {
      for (const auto &theme : AVAILABLE_THEMES) {
        ImGui::PushID(static_cast<int>(theme.type));
        bool is_selected = theme_ptr_ && (*theme_ptr_ == theme.type);
        const char *theme_icon =
            (theme.type == ThemeType::DocumentDark || theme.type == ThemeType::DocumentMidnight)
                ? ICON_FA_MOON
                : (theme.type == ThemeType::DocumentLight ? ICON_FA_SUN : ICON_FA_CIRCLE);
        ImGui::PushStyleColor(ImGuiCol_Text, theme.preview_color);
        ImGui::TextUnformatted(ICON_FA_SQUARE);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        std::string label = std::string(theme_icon) + " " + theme.name;
        if (ImGui::Selectable(label.c_str(), is_selected)) {
          ApplyTheme(theme.type);
          if (theme_ptr_) *theme_ptr_ = theme.type;
          if (on_apply_settings_) on_apply_settings_();
        }
        if (ImGui::IsItemHovered() && theme.description) ImGui::SetTooltip("%s", theme.description);
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }

    if (theme_ptr_) {
      ImGui::SameLine();
      auto it = std::ranges::find_if(AVAILABLE_THEMES, [this](const ThemeInfo &ti) {
        return ti.type == *theme_ptr_;
      });
      if (it != std::end(AVAILABLE_THEMES)) {
        ImGui::TextUnformatted(it->description);
      }
    }

    ImGui::Spacing();
  }

  renderTypographySection();

  if (ImGui::CollapsingHeader(ICON_FA_PAINTBRUSH " Brushes",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();
    if (app_settings_) {
      static constexpr const char *kAnimModes[] = {"Off", "On Hover", "Always"};
      int mode_idx = std::clamp(static_cast<int>(app_settings_->uiAnimationMode), 0, 2);
      ImGui::SetNextItemWidth(220.0f);
      if (ImGui::Combo("Palette Icon Animation", &mode_idx, kAnimModes, 3)) {
        app_settings_->uiAnimationMode = static_cast<UiAnimationMode>(mode_idx);
        if (on_apply_settings_) on_apply_settings_();
      }
      ImGui::Spacing();
    }

    if (!brush_settings_) {
      ImGui::TextDisabled("Brush settings are unavailable.");
    } else {
      bool eraserLeaveUnique = brush_settings_->getEraserLeaveUniqueItems();
      if (ImGui::Checkbox("Eraser leaves unique items", &eraserLeaveUnique)) {
        brush_settings_->setEraserLeaveUniqueItems(eraserLeaveUnique);
        if (on_apply_settings_) {
          on_apply_settings_();
        }
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Preserve complex items (containers with contents, action/unique "
            "IDs, text, teleports, charges), borders on left-drag, and complex "
            "ground on Ctrl-drag for Eraser and Doodad brushes.");
      }
    }

    ImGui::Spacing();
  }

  renderSelectionSection();
  renderPaletteTooltipSection();

  if (view_settings_ && ImGui::CollapsingHeader(ICON_FA_MAP " Minimap",
                                                ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();
    int delay = std::clamp(view_settings_->minimap_update_delay_ms, 50, 5000);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::SliderInt("Minimap Update Delay", &delay, 50, 5000, "%d ms")) {
      view_settings_->minimap_update_delay_ms = delay;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) on_apply_settings_();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("Debounce interval for refreshing dirty minimap chunks while editing.");
    ImGui::Spacing();
  }

  renderIngamePreviewSection();
}

void PreferencesDialog::renderSecondaryClientTab() {
  ImGui::Spacing();

  // Description
  ImGui::TextWrapped(
      "Load a secondary client to visualize items missing from your primary "
      "client. Items from the secondary client will render with a red tint.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Check if secondary client is already loaded
  auto *sec_client = secondary_client_.get();
  bool is_loaded = sec_client && sec_client->isLoaded();

  if (is_loaded) {
    bool is_active = sec_client->isActive();

    if (is_active) {
      ImGui::TextColored(SC::SuccessText(),
                         ICON_FA_CHECK " Secondary Client Active");
    } else {
      ImGui::TextColored(SC::WarningText(),
                         ICON_FA_PAUSE " Secondary Client Loaded (Inactive)");
    }

    ImGui::Spacing();

    // Wrap long folder paths safely
    ImGui::TextWrapped("Folder: %s", sec_client->getFolderPath().string().c_str());
    ImGui::Text("Version: %u.%02u", sec_client->getClientVersion() / 100,
                sec_client->getClientVersion() % 100);
    ImGui::Text("Items: %zu", sec_client->getItemCount());

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Activate/Deactivate toggle
    bool active = is_active;
    if (ImGui::Checkbox("Active", &active)) {
      if (on_toggle_secondary_) {
        on_toggle_secondary_(active);
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(When inactive, missing items show as placeholders)");

    ImGui::Spacing();

    // Visual settings (only when active)
    if (is_active) {
      ImGui::TextUnformatted("Visual Settings:");

      float tint = sec_client->getTintIntensity();
      ImGui::SetNextItemWidth(200);
      if (ImGui::SliderFloat("Tint Intensity", &tint, 0.0f, 1.0f, "%.2f")) {
        sec_client->setTintIntensity(tint);
      }
      ImGui::SameLine();
      ImGui::TextDisabled("(Red overlay strength)");

      float alpha = sec_client->getAlphaMultiplier();
      ImGui::SetNextItemWidth(200);
      if (ImGui::SliderFloat("Opacity", &alpha, 0.3f, 1.0f, "%.2f")) {
        sec_client->setAlphaMultiplier(alpha);
      }
      ImGui::SameLine();
      ImGui::TextDisabled("(Item transparency)");

      ImGui::Spacing();
    }

    // Unload button
    if (ImGui::Button(ICON_FA_TRASH " Unload Secondary Client",
                      ImVec2(-1, 30))) {
      if (on_unload_secondary_) {
        on_unload_secondary_();
        secondary_error_.clear();
      }
    }
  } else {
    // Configured client selector alongside Custom Folder...
    if (!secondary_presets_.empty()) {
      ImGui::TextUnformatted("Configured Client Profile:");
      const char *combo_preview =
          (selected_secondary_preset_ >= 0 &&
           selected_secondary_preset_ <
               static_cast<int>(secondary_presets_.size()))
              ? secondary_presets_[selected_secondary_preset_].label.c_str()
              : "Custom Folder...";

      ImGui::SetNextItemWidth(-1.0f);
      if (ImGui::BeginCombo("##SecondaryClientPreset", combo_preview)) {
        for (size_t i = 0; i < secondary_presets_.size(); ++i) {
          ImGui::PushID(static_cast<int>(secondary_presets_[i].index));
          const bool is_sel =
              (selected_secondary_preset_ == static_cast<int>(i));
          const ImVec4 item_col = secondary_presets_[i].files_valid
                                      ? SC::SuccessText()
                                      : SC::WarningText();
          ImGui::PushStyleColor(ImGuiCol_Text, item_col);
          if (ImGui::Selectable(secondary_presets_[i].label.c_str(), is_sel)) {
            selected_secondary_preset_ = static_cast<int>(i);
            ::MapEditor::Utils::copyTruncate(
                secondary_folder_path_,
                secondary_presets_[i].folder_path.string().c_str());
            secondary_error_.clear();
          }
          ImGui::PopStyleColor();
          ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable("Custom Folder...",
                              selected_secondary_preset_ < 0)) {
          selected_secondary_preset_ = -1;
        }
        ImGui::EndCombo();
      }
      ImGui::Spacing();
    }

    // Input field for folder
    ImGui::TextWrapped(
        "Client Folder (containing Tibia.dat/Tibia.spr or Protobuf assets):");
    const float browse_w = ImGui::GetFrameHeight() + 12.0f;
    ImGui::SetNextItemWidth(
        std::max(120.0f, ImGui::GetContentRegionAvail().x - browse_w -
                             ImGui::GetStyle().ItemSpacing.x));
    if (ImGui::InputText("##FolderPath", secondary_folder_path_,
                         sizeof(secondary_folder_path_))) {
      selected_secondary_preset_ = -1;
    }
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseFolder",
                      ImVec2(browse_w, 0))) {
      NFD::UniquePath outPath;
      if (NFD::PickFolder(outPath) == NFD_OKAY) {
        ::MapEditor::Utils::copyTruncate(secondary_folder_path_, outPath.get());
        selected_secondary_preset_ = -1;
        secondary_error_.clear();
      }
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Browse for custom client folder");
    }

    ImGui::TextWrapped(
        "Client version will be auto-detected from client files/signatures.");

    ImGui::Spacing();

    // Error display (wrapped for long paths/messages)
    if (!secondary_error_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
      ImGui::TextWrapped(ICON_FA_TRIANGLE_EXCLAMATION " %s",
                         secondary_error_.c_str());
      ImGui::PopStyleColor();
      ImGui::Spacing();
    }

    // Load button (Primary CTA)
    const bool can_load = secondary_folder_path_[0] != '\0';
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    ImGui::BeginDisabled(!can_load);
    if (ImGui::Button(ICON_FA_DOWNLOAD " Load Secondary Client",
                      ImVec2(-1, 30))) {
      if (on_load_secondary_) {
        secondary_error_.clear();
        bool success =
            on_load_secondary_(std::filesystem::path(secondary_folder_path_));

        if (!success) {
          secondary_error_ =
              "Failed to load secondary client. Verify the folder contains valid "
              "client assets (Tibia.dat/Tibia.spr or assets/catalog-content.json).";
        }
      }
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(4);
    if (!can_load && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(
          "Select a configured client or enter a client folder path first");
    }
  }
}

} // namespace UI
} // namespace MapEditor
