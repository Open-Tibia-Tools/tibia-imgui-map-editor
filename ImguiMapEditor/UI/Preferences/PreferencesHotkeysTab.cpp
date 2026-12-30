#include "UI/Preferences/PreferencesHotkeysTab.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Services/HotkeyRegistry.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/HotkeyEditorModal.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstddef>
#include <imgui.h>
#include <memory>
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

PreferencesHotkeysTab::PreferencesHotkeysTab()
    : hotkey_editor_modal_(std::make_unique<HotkeyEditorModal>()) {}
PreferencesHotkeysTab::~PreferencesHotkeysTab() = default;

void PreferencesHotkeysTab::setHotkeyRegistry(
    Services::HotkeyRegistry *registry) noexcept {
  hotkey_registry_ = registry;
  if (hotkey_editor_modal_) {
    hotkey_editor_modal_->setHotkeyRegistry(registry);
  }
}

void PreferencesHotkeysTab::setFeedbackSink(
    Core::UserFeedback::IFeedbackSink *feedback) noexcept {
  feedback_ = feedback;
  if (hotkey_editor_modal_) {
    hotkey_editor_modal_->setFeedbackSink(feedback);
  }
}

Core::UserFeedback::IDirtyDraftGuard *
PreferencesHotkeysTab::getDirtyDraftGuard() noexcept {
  return hotkey_editor_modal_.get();
}

bool PreferencesHotkeysTab::isEditorModalOpen() const {
  return hotkey_editor_modal_ != nullptr && hotkey_editor_modal_->isOpen();
}

void PreferencesHotkeysTab::renderEditorModal() {
  if (hotkey_editor_modal_) {
    (void)hotkey_editor_modal_->render(hotkey_registry_, feedback_);
  }
}

void PreferencesHotkeysTab::render(bool render_editor_inline) {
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

  if (render_editor_inline) {
    renderEditorModal();
  }

  ImGui::Spacing();
  renderBindingsTable(sorted_bindings);
  ImGui::Spacing();
  renderResetButton();
}

void PreferencesHotkeysTab::executeResetAllToDefaults() {
  if (!hotkey_registry_) {
    return;
  }
  hotkey_registry_->resetToDefaults();
  if (hotkey_editor_modal_) {
    hotkey_editor_modal_->syncFromRegistry(*hotkey_registry_);
  }

  if (hotkey_registry_->saveToUserConfig()) {
    Core::UserFeedback::postStatusOrLog(
        feedback_, Core::UserFeedback::Severity::Success, "Hotkeys",
        "Hotkeys reset to defaults");
  } else {
    Core::UserFeedback::postAlertOrLog(
        feedback_, Core::UserFeedback::Severity::Error, "Hotkeys",
        "Failed to Save Hotkeys",
        "Hotkeys were reset in memory, but saving to disk failed.");
  }
}

void PreferencesHotkeysTab::renderResetButton() {
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset All to Defaults",
                    ImVec2(-1.0f, 30.0f))) {
    if (feedback_ != nullptr) {
      Core::UserFeedback::requestConfirmChoice(
          *feedback_,
          Core::UserFeedback::ConfirmChoiceSpec{
              .severity = Core::UserFeedback::Severity::Warning,
              .priority = Core::UserFeedback::ModalPriority::Front,
              .title = "Reset All Hotkeys",
              .message =
                  "Reset all keyboard shortcuts to their default bindings?\n\n"
                  "Your custom shortcuts will be overwritten on disk.",
              .source = "Hotkeys",
              .owner_token = feedback_owner_.token(),
              .confirm_label = "Reset All",
              .confirm_icon = ICON_FA_ROTATE_LEFT,
              .confirm_tooltip =
                  "Overwrite all custom shortcuts with defaults",
              .confirm_emphasis =
                  Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
              .on_confirm = [this]() { executeResetAllToDefaults(); },
              .cancel_icon = ICON_FA_XMARK,
              .cancel_tooltip = "Keep current keyboard shortcuts (Esc)",
          });
    } else {
      executeResetAllToDefaults();
    }
  }
  Utils::SetActionTooltip(
      true, "Restore all keyboard shortcuts to their built-in defaults", {});
}

} // namespace MapEditor::UI
