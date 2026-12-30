#pragma once

#include "Core/ScopedOwnerToken.h"
#include <memory>

namespace MapEditor::Core::UserFeedback {
class IDirtyDraftGuard;
class IFeedbackSink;
}

namespace MapEditor::Services {
class HotkeyRegistry;
}

namespace MapEditor::UI {

class HotkeyEditorModal;

/**
 * Owns state and rendering for the Preferences -> Hotkeys tab.
 */
class PreferencesHotkeysTab {
public:
  PreferencesHotkeysTab();
  ~PreferencesHotkeysTab();
  PreferencesHotkeysTab(const PreferencesHotkeysTab &) = delete;
  PreferencesHotkeysTab &operator=(const PreferencesHotkeysTab &) = delete;

  void setHotkeyRegistry(Services::HotkeyRegistry *registry) noexcept;
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept;

  [[nodiscard]] Core::UserFeedback::IDirtyDraftGuard *
  getDirtyDraftGuard() noexcept;
  [[nodiscard]] bool isEditorModalOpen() const;

  void render(bool render_editor_inline = true);
  void renderEditorModal();

private:
  void renderResetButton();
  void executeResetAllToDefaults();

  Services::HotkeyRegistry *hotkey_registry_ = nullptr;
  Core::UserFeedback::IFeedbackSink *feedback_ = nullptr;
  Core::ScopedOwner feedback_owner_;
  std::unique_ptr<HotkeyEditorModal> hotkey_editor_modal_;
};

} // namespace MapEditor::UI
