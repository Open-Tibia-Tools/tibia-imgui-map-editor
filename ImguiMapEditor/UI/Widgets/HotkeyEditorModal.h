#pragma once

#include "Core/KeyCodes.h"
#include "Domain/HotkeyDefinitions.h"
#include "UI/Utils/UIUtils.h"
#include <string>
#include <vector>

namespace MapEditor::Core::UserFeedback {
class IFeedbackSink;
} // namespace MapEditor::Core::UserFeedback

namespace MapEditor::Services {
class HotkeyRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Native Dear ImGui modal for inspecting and rebinding keyboard/mouse hotkeys.
 * Uses Core::KeyCode / Core::KeyMod and ImGuiKey directly (zero static locals).
 */
class HotkeyEditorModal final {
public:
  ~HotkeyEditorModal() = default;

  static constexpr const char *kPopupTitle =
      "Hotkeys Editor###HotkeyEditorModal";
  static constexpr const char *kDirtyPopupTitle =
      "Hotkeys Editor*###HotkeyEditorModal";

  enum class EditResult { None, Applied, Cleared, Closed };

  struct DraftState {
    std::vector<Domain::HotkeyBinding> bindings;
    int selected_index = -1;
    Core::KeyCode pending_key = Core::KeyCode::None;
    Core::MouseButton pending_mouse_button = Core::MouseButton::Left;
    Core::KeyMod pending_mods = Core::KeyMod::None;
    bool pending_is_mouse = false;
  };

  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    feedback_sink_ = feedback;
  }

  void open(const Services::HotkeyRegistry &registry);
  void syncFromRegistry(const Services::HotkeyRegistry &registry);

  EditResult render(Services::HotkeyRegistry *registry,
                    Core::UserFeedback::IFeedbackSink *feedback = nullptr);

  [[nodiscard]] bool isOpen() const noexcept {
    return is_open_ || should_open_;
  }
  [[nodiscard]] bool isDraftDirty() const noexcept;
  [[nodiscard]] const char *popupTitle() const noexcept {
    return isDraftDirty() ? kDirtyPopupTitle : kPopupTitle;
  }
  [[nodiscard]] const DraftState &draft() const noexcept { return draft_; }

  void selectIndex(int index) noexcept;
  void clearPending() noexcept;
  void togglePendingMod(Core::KeyMod mod) noexcept;

  [[nodiscard]] std::string formatPendingShortcut() const;

  bool applyPending(Services::HotkeyRegistry &registry,
                    Core::UserFeedback::IFeedbackSink *feedback = nullptr);

private:
  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback = nullptr)
      const noexcept;
  [[nodiscard]] bool
  canApplyPendingFor(const Services::HotkeyRegistry *registry) const noexcept;
  void capturePhysicalKeyInput();
  void renderActionList(float height);
  void renderKeyboardPanel(float height,
                           const Services::HotkeyRegistry *registry);
  [[nodiscard]] Domain::HotkeyBinding buildPendingBinding() const;

  bool is_open_ = false;
  bool should_open_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  DraftState draft_{};
  float list_width_ = 240.0f;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
};

} // namespace MapEditor::UI
