// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "../Utils/StringCopy.h"
#include "UI/Core/Theme.h"
#include "../ext/imhotkey/imHotKey.h"
#include "IO/HotkeyJsonReader.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/OtbmSettings.h"
#include "Services/SecondaryClientData.h"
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

bool saveHotkeysToFile(const Domain::HotkeyBindingMap& bindings) {
    std::vector<std::filesystem::path> save_paths = {"data/hotkeys.json",
                                                      "../data/hotkeys.json"};
    for (const auto& path : save_paths) {
        if (std::filesystem::exists(path.parent_path()) ||
            path.parent_path().empty()) {
            return IO::HotkeyJsonReader::save(path, bindings);
        }
    }
    return false;
}

void PreferencesDialog::show() { should_open_ = true; }

PreferencesDialog::Result PreferencesDialog::render() {
  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup("Preferences###PreferencesDialog");
    should_open_ = false;
    is_open_ = true;
  }

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(550, 450), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal("Preferences###PreferencesDialog", nullptr, 0)) {
    // Tab bar for different categories
    if (ImGui::BeginTabBar("PreferencesTabs")) {
      if (ImGui::BeginTabItem(ICON_FA_GEAR " General")) {
        ImGui::Spacing();
        ImGui::TextDisabled(ICON_FA_HAMMER " Coming Soon");
        ImGui::Spacing();
        ImGui::Text(
            "General preferences will be available in a future update.");
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_PEN " Editor")) {
        renderEditorTab();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_DISPLAY " Graphics")) {
        ImGui::Spacing();
        ImGui::TextDisabled(ICON_FA_HAMMER " Coming Soon");
        ImGui::Spacing();
        ImGui::Text(
            "Graphics preferences will be available in a future update.");
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_KEYBOARD " Hotkeys")) {
        renderHotkeysTab();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_FILE " OTBM")) {
        renderOtbmTab();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_CLONE " Secondary Client")) {
        renderSecondaryClientTab();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }

    // Close button at bottom (hidden when OTBM tab has its own footer)
    if (!otbm_tab_active_) {
    float button_width = 100.0f;
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 40);
    ImGui::Separator();
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - button_width) * 0.5f);
    if (ImGui::Button(ICON_FA_CHECK " Close", ImVec2(button_width, 0))) {
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    otbm_tab_active_ = false;

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Closed;
  }

  return result;
}

void PreferencesDialog::renderEditorTab() {
  ImGui::Spacing();

  // === Theme ===
  if (ImGui::CollapsingHeader(ICON_FA_PALETTE " Theme", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();

    float combo_width = 220.0f;
    ImGui::TextUnformatted("Select Theme");

    const char* current_name = "Select Theme";
    if (theme_ptr_) {
      current_name = GetThemeName(*theme_ptr_);
    }

    ImGui::SetNextItemWidth(combo_width);
    if (ImGui::BeginCombo("##ThemeCombo", current_name)) {
      for (const auto& theme : AVAILABLE_THEMES) {
        bool is_selected = theme_ptr_ && (*theme_ptr_ == theme.type);

        const char* theme_icon = ICON_FA_CIRCLE;
        switch (theme.type) {
          case ThemeType::DocumentDark:   theme_icon = ICON_FA_MOON; break;
          case ThemeType::DocumentMidnight: theme_icon = ICON_FA_MOON; break;
          case ThemeType::DocumentLight:  theme_icon = ICON_FA_SUN; break;
        }

        ImGui::PushStyleColor(ImGuiCol_Text, theme.preview_color);
        ImGui::Text("%s", ICON_FA_SQUARE);
        ImGui::PopStyleColor();
        ImGui::SameLine();

        std::string label = std::string(theme_icon) + " " + theme.name;

        if (ImGui::Selectable(label.c_str(), is_selected)) {
          ApplyTheme(theme.type);
          if (theme_ptr_) {
            *theme_ptr_ = theme.type;
          }
          if (on_apply_settings_) {
            on_apply_settings_();
          }
        }
        if (ImGui::IsItemHovered() && theme.description) {
          ImGui::SetTooltip("%s", theme.description);
        }
      }
      ImGui::EndCombo();
    }

    if (theme_ptr_) {
      ImGui::SameLine();
      auto it = std::ranges::find_if(
          AVAILABLE_THEMES, [this](const ThemeInfo& ti) { return ti.type == *theme_ptr_; });
      if (it != std::end(AVAILABLE_THEMES)) {
        ImGui::TextUnformatted(it->description);
      }
    }

    ImGui::Spacing();
  }

  if (ImGui::CollapsingHeader(ICON_FA_PAINTBRUSH " Brushes",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();

    if (!brush_settings_) {
      ImGui::TextDisabled("Brush settings are unavailable.");
    } else {
      bool eraserLeaveUnique = brush_settings_->getEraserLeaveUniqueItems();
      if (ImGui::Checkbox("Eraser leaves unique items",
                          &eraserLeaveUnique)) {
        brush_settings_->setEraserLeaveUniqueItems(eraserLeaveUnique);
        if (on_apply_settings_) {
          on_apply_settings_();
        }
      }
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Preserve complex stacked doodad items such as containers with "
            "contents and items carrying action or unique ids.");
      }
    }

    ImGui::Spacing();
  }
}

void PreferencesDialog::renderSecondaryClientTab() {
  ImGui::Spacing();

  // Description
  ImGui::TextWrapped(
      "Load a secondary client to visualize items missing from your primary "
      "client. "
      "Items from the secondary client will render with a red tint.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Check if secondary client is already loaded
  auto *sec_client = secondary_client_.get();
  bool is_loaded = sec_client && sec_client->isLoaded();

  if (is_loaded) {
    // Show loaded status with green indicator
    bool is_active = sec_client->isActive();

    if (is_active) {
      ImGui::TextColored(SC::SAVED,
                         ICON_FA_CHECK " Secondary Client Active");
    } else {
      ImGui::TextColored(SC::WARNING,
                         ICON_FA_PAUSE " Secondary Client Loaded (Inactive)");
    }

    ImGui::Spacing();

    // Show folder path
    ImGui::Text("Folder: %s", sec_client->getFolderPath().string().c_str());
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
      ImGui::Text("Visual Settings:");

      // Tint Intensity slider
      float tint = sec_client->getTintIntensity();
      ImGui::SetNextItemWidth(200);
      if (ImGui::SliderFloat("Tint Intensity", &tint, 0.0f, 1.0f, "%.2f")) {
        sec_client->setTintIntensity(tint);
      }
      ImGui::SameLine();
      ImGui::TextDisabled("(Red overlay strength)");

      // Alpha/Transparency slider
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
    // Input field for folder
    ImGui::Text("Client Folder (containing Tibia.dat, Tibia.spr, items.otb):");
    ImGui::SetNextItemWidth(-50);
    ImGui::InputText("##FolderPath", secondary_folder_path_,
                     sizeof(secondary_folder_path_));
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseFolder")) {
      NFD::UniquePath outPath;
      if (NFD::PickFolder(outPath) == NFD_OKAY) {
        ::MapEditor::Utils::copyTruncate(secondary_folder_path_, outPath.get());
      }
    }

    ImGui::TextDisabled(
        "Client version will be auto-detected from DAT/SPR signatures.");

    ImGui::Spacing();

    // Error display
    if (!secondary_error_.empty()) {
      ImGui::TextColored(SC::DANGER,
                         ICON_FA_TRIANGLE_EXCLAMATION " %s",
                         secondary_error_.c_str());
      ImGui::Spacing();
    }

    // Load button
    bool can_load = secondary_folder_path_[0] != '\0';
    ImGui::BeginDisabled(!can_load);
    if (ImGui::Button(ICON_FA_DOWNLOAD " Load Secondary Client",
                      ImVec2(-1, 30))) {
      if (on_load_secondary_) {
        secondary_error_.clear();
        bool success =
            on_load_secondary_(std::filesystem::path(secondary_folder_path_));

        if (!success) {
          secondary_error_ = "Failed to load. Check folder contains Tibia.dat, "
                             "Tibia.spr, items.otb";
        }
      }
    }
    ImGui::EndDisabled();
  }
}

} // namespace UI
} // namespace MapEditor
