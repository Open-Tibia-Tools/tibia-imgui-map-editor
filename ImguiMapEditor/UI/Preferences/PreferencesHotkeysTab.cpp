#include "UI/Preferences/PreferencesHotkeysTab.h"

#include "Services/HotkeyRegistry.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/HotkeyEditorModal.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstddef>
#include <imgui.h>
#include <memory>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {

void renderBindingsTable(
    const std::vector<const Domain::HotkeyBinding *> &sorted_bindings) {
  const float avail_height = ImGui::GetContentRegionAvail().y - 80.0f;
  if (avail_height <= 80.0f) {
    return;
  }

  if (ImGui::BeginChild("HotkeysTableContainer", ImVec2(0.0f, avail_height),
                        true)) {
    if (ImGui::BeginTable("HotkeysTable", 3,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
      ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed,
                              200.0f);
      ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed,
                              120.0f);
      ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableHeadersRow();

      for (size_t i = 0; i < sorted_bindings.size(); ++i) {
        const auto *binding = sorted_bindings[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(binding->action_id.c_str());

        ImGui::TableNextColumn();
        const std::string shortcut =
            Services::HotkeyRegistry::formatShortcut(*binding);
        ImGui::TextColored(SC::InfoText(), "%s",
                           shortcut.empty() ? "(none)" : shortcut.c_str());

        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", binding->category.c_str());
        ImGui::PopID();
      }
      ImGui::EndTable();
    }
  }
  ImGui::EndChild();
}

} // namespace

PreferencesHotkeysTab::PreferencesHotkeysTab() = default;
PreferencesHotkeysTab::~PreferencesHotkeysTab() = default;

bool PreferencesHotkeysTab::isEditorModalOpen() const {
  return ImGui::IsPopupOpen(HotkeyEditorModal::kPopupTitle);
}

void PreferencesHotkeysTab::render() {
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

  if (!hotkey_editor_modal_) {
    hotkey_editor_modal_ = std::make_unique<HotkeyEditorModal>();
  }

  const auto &bindings_map = hotkey_registry_->getAllBindings();
  if (bindings_map.empty()) {
    ImGui::TextUnformatted("No hotkeys configured.");
    return;
  }

  std::vector<const Domain::HotkeyBinding *> sorted_bindings;
  sorted_bindings.reserve(bindings_map.size());
  for (const auto &[id, binding] : bindings_map) {
    (void)id;
    sorted_bindings.push_back(&binding);
  }
  std::sort(sorted_bindings.begin(), sorted_bindings.end(),
            [](const Domain::HotkeyBinding *a, const Domain::HotkeyBinding *b) {
              if (a->category != b->category) {
                return a->category < b->category;
              }
              return a->action_id < b->action_id;
            });

  if (ImGui::Button(ICON_FA_KEYBOARD " Open Keyboard Editor",
                    ImVec2(-1.0f, 35.0f))) {
    hotkey_editor_modal_->open(*hotkey_registry_);
  }

  hotkey_editor_modal_->render(hotkey_registry_);

  ImGui::Spacing();
  renderBindingsTable(sorted_bindings);
  ImGui::Spacing();
  renderResetButton();
}

void PreferencesHotkeysTab::renderResetButton() {
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset All to Defaults",
                    ImVec2(-1.0f, 30.0f))) {
    *hotkey_registry_ = Services::HotkeyRegistry::createDefaults();
    hotkey_editor_modal_->syncFromRegistry(*hotkey_registry_);

    if (Services::HotkeyRegistry::saveToUserConfig(
            hotkey_registry_->getAllBindings())) {
      spdlog::info("Hotkeys reset to defaults");
    } else {
      spdlog::error("Failed to save hotkeys to file");
    }
  }
}

} // namespace MapEditor::UI
