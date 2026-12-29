#pragma once

#include <memory>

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

  void setHotkeyRegistry(Services::HotkeyRegistry *registry) noexcept {
    hotkey_registry_ = registry;
  }

  [[nodiscard]] bool isEditorModalOpen() const;

  void render();

private:
  void renderResetButton();

  Services::HotkeyRegistry *hotkey_registry_ = nullptr;
  std::unique_ptr<HotkeyEditorModal> hotkey_editor_modal_;
};

} // namespace MapEditor::UI
