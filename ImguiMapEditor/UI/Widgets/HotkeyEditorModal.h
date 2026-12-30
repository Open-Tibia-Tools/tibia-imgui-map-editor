#pragma once

#include "Core/Feedback/IDirtyDraftGuard.h"
#include "Core/KeyCodes.h"
#include "Core/ScopedOwnerToken.h"
#include "Domain/HotkeyDefinitions.h"
#include "UI/Utils/UIUtils.h"
#include <cstdint>
#include <functional>
#include <optional>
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
class HotkeyEditorModal final : public Core::UserFeedback::IDirtyDraftGuard {
public:
  ~HotkeyEditorModal() override = default;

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
  void setHotkeyRegistry(Services::HotkeyRegistry *registry) noexcept {
    active_registry_ = registry;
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
  [[nodiscard]] bool hasPendingDirtyChoice() const noexcept {
    return dirty_choice_pending_;
  }
  [[nodiscard]] const DraftState &draft() const noexcept { return draft_; }

  void selectIndex(int index) noexcept;
  void clearPending() noexcept;
  void togglePendingMod(Core::KeyMod mod) noexcept;

  [[nodiscard]] std::string formatPendingShortcut() const;

  bool applyPending(Services::HotkeyRegistry &registry,
                    Core::UserFeedback::IFeedbackSink *feedback = nullptr);

  // === Core::UserFeedback::IDirtyDraftGuard ===
  [[nodiscard]] Core::UserFeedback::DraftGuardScope
  guardScope() const noexcept override {
    return Core::UserFeedback::DraftGuardScope::AppWide;
  }
  [[nodiscard]] std::optional<Core::UserFeedback::DirtyDraftInfo>
  inspectDirtyDraft(std::optional<uint64_t> session_id_filter) const override;
  void saveDirtyDraft(std::optional<uint64_t> session_id_filter,
                      std::function<void(bool saved)> on_done) override;
  void discardDirtyDraft(std::optional<uint64_t> session_id_filter) override;

private:
  enum class PendingGuardAction : uint8_t {
    Close,
    SwitchAction,
  };

  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback = nullptr)
      const noexcept;
  [[nodiscard]] bool
  canApplyPendingFor(const Services::HotkeyRegistry *registry) const noexcept;
  void closeDeferred() noexcept;
  void requestDirtyChoice(PendingGuardAction action, int target_index,
                          Services::HotkeyRegistry *registry,
                          Core::UserFeedback::IFeedbackSink &sink);
  void capturePhysicalKeyInput();
  void renderActionList(float height, Services::HotkeyRegistry *registry,
                        Core::UserFeedback::IFeedbackSink *sink);
  void renderKeyboardPanel(float height,
                           const Services::HotkeyRegistry *registry);
  [[nodiscard]] Domain::HotkeyBinding buildPendingBinding() const;

  bool is_open_ = false;
  bool should_open_ = false;
  bool dirty_choice_pending_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  DraftState draft_{};
  float list_width_ = 240.0f;
  Services::HotkeyRegistry *active_registry_ = nullptr;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::ScopedOwner feedback_owner_{};
};

} // namespace MapEditor::UI
