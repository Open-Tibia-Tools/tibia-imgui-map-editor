#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"
#include <string>
#include <vector>

namespace MapEditor::Services {
class HotkeyRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Native Dear ImGui modal for inspecting and rebinding keyboard/mouse hotkeys.
 * Uses Core::KeyCode / Core::KeyMod and ImGuiKey directly (zero static locals).
 */
class HotkeyEditorModal {
public:
  static constexpr const char *kPopupTitle =
      "Hotkeys Editor###HotkeyEditorModal";

  enum class EditResult { None, Applied, Cleared, Closed };

  struct DraftState {
    std::vector<Domain::HotkeyBinding> bindings;
    int selected_index = -1;
    Core::KeyCode pending_key = Core::KeyCode::None;
    Core::MouseButton pending_mouse_button = Core::MouseButton::Left;
    Core::KeyMod pending_mods = Core::KeyMod::None;
    bool pending_is_mouse = false;
  };

  void open(const Services::HotkeyRegistry &registry);
  void syncFromRegistry(const Services::HotkeyRegistry &registry);

  EditResult render(Services::HotkeyRegistry *registry);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] const DraftState &draft() const noexcept { return draft_; }

  void selectIndex(int index) noexcept;
  void clearPending() noexcept;
  void togglePendingMod(Core::KeyMod mod) noexcept;

  [[nodiscard]] std::string formatPendingShortcut() const;

  bool applyPending(Services::HotkeyRegistry &registry);

private:
  void capturePhysicalKeyInput();
  void renderActionList(float height);
  void renderKeyboardPanel(float height,
                           const Services::HotkeyRegistry *registry);
  [[nodiscard]] Domain::HotkeyBinding buildPendingBinding() const;

  bool is_open_ = false;
  bool should_open_ = false;
  DraftState draft_{};
  float list_width_ = 240.0f;
};

} // namespace MapEditor::UI
