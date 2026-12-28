#include "PreferencesDialog.h"
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include "Core/INotificationSink.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/SecondaryClientData.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "ext/imhotkey/imHotKey.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <iterator>
#include <memory>
#include <nfd.hpp>
#include <string>
#include <vector>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;
bool saveHotkeysToFile(const Domain::HotkeyBindingMap& bindings);

struct PreferencesDialog::HotkeyEditorState {
  std::vector<ImHotKey::HotKey> hotkeys;
  std::vector<std::string> names;
  std::vector<std::string> descriptions;
  bool initialized = false;
};

PreferencesDialog::PreferencesDialog() = default;
PreferencesDialog::~PreferencesDialog() = default;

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

  if (!hotkey_editor_state_) {
    hotkey_editor_state_ = std::make_unique<HotkeyEditorState>();
  }
  auto &hotkeys = hotkey_editor_state_->hotkeys;
  auto &names = hotkey_editor_state_->names;
  auto &descriptions = hotkey_editor_state_->descriptions;
  bool &initialized = hotkey_editor_state_->initialized;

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
      std::array<char, 64> shortcut{};
      ImHotKey::GetHotKeyLib(hotkeys[appliedIndex], shortcut.data(),
                             shortcut.size());
      Core::notifySuccess(
          notification_sink_,
          std::format("Set {} to {}", hotkeys[appliedIndex].functionName,
                      shortcut.data()),
          2000);
    } else {
      Core::notifyError(notification_sink_, "Failed to save hotkeys to file",
                        3000);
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
          std::array<char, 64> shortcut{};
          ImHotKey::GetHotKeyLib(hotkeys[i], shortcut.data(), shortcut.size());
          ImGui::TextColored(SC::INFO, "%s",
                             shortcut[0] ? shortcut.data() : "(none)");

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
      Core::notifySuccess(notification_sink_, "Hotkeys reset to defaults",
                          2000);
    } else {
      Core::notifyError(notification_sink_, "Failed to save hotkeys to file",
                        3000);
    }
  }
}

} // namespace UI
} // namespace MapEditor
