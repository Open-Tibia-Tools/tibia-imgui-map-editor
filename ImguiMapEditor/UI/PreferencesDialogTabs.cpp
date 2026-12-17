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
bool saveHotkeysToFile(const Domain::HotkeyBindingMap& bindings);

void PreferencesDialog::renderHotkeysTab() {
  ImGui::Spacing();

  if (!hotkey_registry_) {
    ImGui::TextDisabled("Hotkey registry not available.");
    return;
  }

  ImGui::TextWrapped("Configure keyboard shortcuts. Click an action, then use "
                     "the keyboard editor to assign new keys.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Static storage for editable hotkeys
  static std::vector<ImHotKey::HotKey> hotkeys;
  static std::vector<std::string> names;
  static std::vector<std::string> descriptions;
  static bool initialized = false;

  // Reload from registry when needed
  auto reloadFromRegistry = [&]() {
    hotkeys.clear();
    names.clear();
    descriptions.clear();

    const auto &bindings = hotkey_registry_->getAllBindings();
    // Reserve to avoid reallocations which would invalidate c_str() pointers
    names.reserve(bindings.size());
    descriptions.reserve(bindings.size());
    hotkeys.reserve(bindings.size());

    for (const auto &[action_id, binding] : bindings) {
      names.push_back(action_id);
      descriptions.push_back(binding.category);

      ImHotKey::HotKey hk;
      hk.functionName = names.back().c_str();
      hk.functionLib = descriptions.back().c_str();
      hk.key = binding.key;
      hk.mods = binding.mods;
      hk.isMouse = binding.is_mouse;
      hotkeys.push_back(hk);
    }
    initialized = true;
  };

  if (!initialized || hotkeys.empty()) {
    reloadFromRegistry();
  }

  if (hotkeys.empty()) {
    ImGui::Text("No hotkeys configured.");
    return;
  }

  // Button to open keyboard editor
  if (ImGui::Button(ICON_FA_KEYBOARD " Open Keyboard Editor", ImVec2(-1, 35))) {
    ImGui::OpenPopup("HotKeys Editor");
  }

  // Render the imHotKey editor and handle results
  int appliedIndex = -1;
  ImHotKey::EditResult result = ImHotKey::Edit(hotkeys.data(), hotkeys.size(),
                                               "HotKeys Editor", &appliedIndex);

  // When Apply is clicked, sync immediately
  if (result == ImHotKey::EditResult::Applied && appliedIndex >= 0) {
    // Update registry with the changed binding
    Domain::HotkeyBinding binding;
    binding.action_id = hotkeys[appliedIndex].functionName;
    binding.key = hotkeys[appliedIndex].key;
    binding.mods = hotkeys[appliedIndex].mods;
    binding.category = hotkeys[appliedIndex].functionLib;
    binding.is_mouse = hotkeys[appliedIndex].isMouse;
    hotkey_registry_->registerBinding(binding);

    if (saveHotkeysToFile(hotkey_registry_->getAllBindings())) {
      // Show toast notification
      char shortcut[64];
      ImHotKey::GetHotKeyLib(hotkeys[appliedIndex], shortcut, sizeof(shortcut));
      Presentation::showSuccess(std::string("Set ") +
                                    hotkeys[appliedIndex].functionName + " to " +
                                    shortcut,
                                2000);
    } else {
      Presentation::showError("Failed to save hotkeys to file", 3000);
    }
  }

  ImGui::Spacing();

  // Show current hotkeys - table fills remaining space (minus button height)
  float availHeight =
      ImGui::GetContentRegionAvail().y - 80.0f; // Leave space for button
  if (availHeight > 80.0f) { // Only show if there's enough space
    if (ImGui::BeginChild("HotkeysTableContainer", ImVec2(0, availHeight),
                          true)) {
      if (ImGui::BeginTable("HotkeysTable", 3,
                            ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed,
                                150);
        ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed,
                                100);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        for (size_t i = 0; i < hotkeys.size(); i++) {
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          ImGui::Text("%s", hotkeys[i].functionName);

          ImGui::TableNextColumn();
          char shortcut[64];
          ImHotKey::GetHotKeyLib(hotkeys[i], shortcut, sizeof(shortcut));
          ImGui::TextColored(SC::INFO, "%s",
                             shortcut[0] ? shortcut : "(none)");

          ImGui::TableNextColumn();
          ImGui::TextDisabled("%s", hotkeys[i].functionLib);
        }
        ImGui::EndTable();
      }
    }
    ImGui::EndChild();
  }

  ImGui::Spacing();

  // Reset button
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset All to Defaults",
                    ImVec2(-1, 30))) {
    *hotkey_registry_ = Services::HotkeyRegistry::createDefaults();
    reloadFromRegistry();

    if (saveHotkeysToFile(hotkey_registry_->getAllBindings())) {
      Presentation::showSuccess("Hotkeys reset to defaults", 2000);
    } else {
      Presentation::showError("Failed to save hotkeys to file", 3000);
    }
  }
}

// ========== OTBM Tab ==========

namespace {
const char* kOtbmTypeNames[] = { "Waypoints", "Spawns", "Houses", "Towns", "Zones" };
const char* kOtbmTypeDescs[] = {
    "Read source and write target for waypoint data",
    "Coming soon",
    "Coming soon",
    "Coming soon",
    "Coming soon"
};
const char* kOtbmReadSourceItems[] = { "OTBM", "XML" };
const char* kOtbmReadSourceIcons[] = { ICON_FA_FLOPPY_DISK " ", ICON_FA_FILE " " };
const char* kOtbmWriteTargetItems[] = { "OTBM", "XML" };
const char* kOtbmWriteTargetIcons[] = { ICON_FA_FLOPPY_DISK " ", ICON_FA_FILE " " };
} // namespace

void PreferencesDialog::renderOtbmTab() {
  if (!otbm_settings_) {
    ImGui::TextDisabled("OTBM settings are not available.");
    return;
  }
  otbm_tab_active_ = true;
  auto& style = ImGui::GetStyle();
  bool settings_disabled = !otbm_destructive_ack_;

  // ---- Warning Banner ----
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    ImGui::BeginChild("##otbm_warning", ImVec2(0, 0),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_Text]);
    ImGui::Text("%s  Changing OTBM read/write settings can be destructive.",
                 ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::TextDisabled("Switching formats may cause data to be cleared "
                        "from the previous format on save.");
    ImGui::EndChild();
    ImGui::PopStyleVar();
  }

  ImGui::Spacing();
  ImGui::Checkbox("I understand — enable OTBM preferences", &otbm_destructive_ack_);
  ImGui::Spacing();
  ImGui::Spacing();

  // ---- Main Two-Panel Layout ----
  float category_list_width = 160.0f;
  float footer_height = 52.0f;
  float child_height = ImGui::GetContentRegionAvail().y - footer_height;

  // Left: category list
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
    ImGui::BeginGroup();
    if (ImGui::BeginChild("##otbm_type_list", ImVec2(category_list_width, child_height),
                          ImGuiChildFlags_Borders)) {
      ImGui::TextUnformatted("OTBM Categories");
      ImGui::Separator();
      ImGui::Spacing();

      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 6));
      for (size_t i = 0; i < std::size(kOtbmTypeNames); i++) {
        ImGui::PushID(static_cast<int>(i));
        bool is_selected = (selected_otbm_type_ == static_cast<int>(i));
        if (ImGui::Selectable(kOtbmTypeNames[i], is_selected)) {
          selected_otbm_type_ = static_cast<int>(i);
        }
        ImGui::PopID();
      }
      ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::PopStyleVar();
  }

  ImGui::SameLine();

  // Right: settings panel
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 12));
    ImGui::BeginGroup();
    if (ImGui::BeginChild("##otbm_settings_panel", ImVec2(0, child_height),
                          ImGuiChildFlags_Borders)) {
      if (settings_disabled) {
        ImGui::BeginDisabled();
      }

      ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_Text]);
      ImGui::TextUnformatted(kOtbmTypeNames[selected_otbm_type_]);
      ImGui::PopStyleColor();
      ImGui::TextDisabled("%s", kOtbmTypeDescs[selected_otbm_type_]);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      renderOtbmSettingsPanel();

      if (settings_disabled) {
        ImGui::EndDisabled();
      }
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::PopStyleVar();
  }

  // ---- Footer ----
  float btn_width = 120.0f;
  float btn_area_width = btn_width * 3 + style.ItemSpacing.x * 2;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));
  ImGui::BeginChild("##otbm_footer", ImVec2(0, 0),
                    ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
  ImGui::PopStyleVar();

  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(style.Colors[ImGuiCol_TextDisabled],
                     "%s  Changes take effect after restart.",
                     ICON_FA_CIRCLE_INFO);
  ImGui::SameLine();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - btn_area_width);

  if (ImGui::Button("Defaults", ImVec2(btn_width, 0))) {
    otbm_settings_->waypoint_read = Domain::OtbmReadSource::Otbm;
    otbm_settings_->waypoint_write = Domain::OtbmWriteTarget::Otbm;
    if (on_apply_settings_) {
      on_apply_settings_();
    }
    Presentation::showSuccess("OTBM settings restored to defaults", 2000);
  }
  ImGui::SameLine();
  if (ImGui::Button("Apply", ImVec2(btn_width, 0))) {
    if (on_apply_settings_) {
      on_apply_settings_();
      Presentation::showSuccess("OTBM settings saved", 2000);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Close", ImVec2(btn_width, 0))) {
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }

  ImGui::EndChild();
}

void PreferencesDialog::renderOtbmSettingsPanel() {
  if (!otbm_settings_) return;

  float panel_width = ImGui::GetContentRegionAvail().x;
  float combo_width = panel_width * 0.48f;

  auto renderCombo = [](const char* label, int* val, const char* const items[],
                        const char* const icons[], int count) -> bool {
    const char* preview = (items[*val]);
    const char* preview_icon = (icons[*val]);
    bool changed = false;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(label, std::format("{}{}", preview_icon, preview).c_str())) {
      for (int i = 0; i < count; i++) {
        ImGui::PushID(i);
        bool sel = (*val == i);
        if (ImGui::Selectable(std::format("{}{}", icons[i], items[i]).c_str(), sel)) {
          *val = i;
          changed = true;
        }
        if (sel) {
          ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    return changed;
  };

  switch (selected_otbm_type_) {
  case 0: { // Waypoints
    ImGui::SetNextItemWidth(combo_width);
    ImGui::TextUnformatted("Read source");
    ImGui::Spacing();
    int read_val = static_cast<int>(otbm_settings_->waypoint_read);
    if (renderCombo("##ws_read", &read_val, kOtbmReadSourceItems, kOtbmReadSourceIcons, 2)) {
      otbm_settings_->waypoint_read = static_cast<Domain::OtbmReadSource>(read_val);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Select the format used as source for reading.");

    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Spacing();

    ImGui::TextUnformatted("Write target");
    ImGui::Spacing();
    int write_val = static_cast<int>(otbm_settings_->waypoint_write);
    if (renderCombo("##ws_write", &write_val, kOtbmWriteTargetItems, kOtbmWriteTargetIcons, 2)) {
      otbm_settings_->waypoint_write = static_cast<Domain::OtbmWriteTarget>(write_val);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Select the format used as target for writing.");

    break;
  }
  case 1: // Spawns
  case 2: // Houses
  case 3: // Towns
  case 4: // Zones
    ImGui::TextDisabled("No settings available yet.");
    break;
  }
}

} // namespace UI
} // namespace MapEditor
