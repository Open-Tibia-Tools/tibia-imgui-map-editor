#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"
#include <string>
#include <vector>

namespace MapEditor::Core {
class INotificationSink;
} // namespace MapEditor::Core

namespace MapEditor::Services {
class HotkeyRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Native Dear ImGui modal for inspecting and rebinding keyboard/mouse hotkeys.
 * Uses Core::KeyCode / Core::KeyMod and ImGuiKey directly (zero GLFW, zero static locals).
 */
class HotkeyEditorModal {
public:
  static constexpr const char *kPopupTitle =
      "Hotkeys Editor###HotkeyEditorModal";

  enum class EditResult { None, Applied, Cleared, Closed };

  void open(const Services::HotkeyRegistry &registry);
  void syncFromRegistry(const Services::HotkeyRegistry &registry);

  EditResult render(Services::HotkeyRegistry *registry,
                    Core::INotificationSink *notification_sink = nullptr);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] size_t getBindingCount() const noexcept {
    return bindings_.size();
  }
  [[nodiscard]] int getSelectedIndex() const noexcept {
    return selected_index_;
  }

  void selectIndex(int index) noexcept;
  void clearPending() noexcept;
  void setPendingKey(Core::KeyCode key, Core::KeyMod mods) noexcept;
  void setPendingMouse(Core::MouseButton button, Core::KeyMod mods) noexcept;
  void togglePendingMod(Core::KeyMod mod) noexcept;

  [[nodiscard]] Core::KeyCode getPendingKey() const noexcept {
    return pending_key_;
  }
  [[nodiscard]] Core::MouseButton getPendingMouseButton() const noexcept {
    return pending_mouse_button_;
  }
  [[nodiscard]] Core::KeyMod getPendingMods() const noexcept {
    return pending_mods_;
  }
  [[nodiscard]] bool isPendingMouse() const noexcept {
    return pending_is_mouse_;
  }

  [[nodiscard]] std::string formatPendingShortcut() const;

  bool applyPending(Services::HotkeyRegistry &registry,
                    Core::INotificationSink *notification_sink = nullptr);

private:
  void capturePhysicalKeyInput();
  void renderActionList(float height);
  void renderKeyboardPanel(float height,
                           const Services::HotkeyRegistry *registry);
  [[nodiscard]] Domain::HotkeyBinding buildPendingBinding() const;

  bool is_open_ = false;
  bool should_open_ = false;
  std::vector<Domain::HotkeyBinding> bindings_;
  int selected_index_ = -1;
  Core::KeyCode pending_key_ = Core::KeyCode::None;
  Core::MouseButton pending_mouse_button_ = Core::MouseButton::Left;
  Core::KeyMod pending_mods_ = Core::KeyMod::None;
  bool pending_is_mouse_ = false;
  float list_width_ = 240.0f;
};

} // namespace MapEditor::UI
