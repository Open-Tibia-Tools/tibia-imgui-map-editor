#pragma once

#include "Application/EditorSession.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ScopedOwnerToken.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace MapEditor {

class AppStateManager;

namespace Services {
struct AppSettings;
class ClientVersionRegistry;
} // namespace Services

namespace AppLogic {

class MapTabManager;
class SessionLifecycleManager;

/**
 * Transactional close / client-switch / exit state machine (RME Redux parity).
 *
 * Guarantees:
 *  - Duplicate close/exit triggers while active are ignored cleanly.
 *  - Tab mutations freeze while prompting/saving maps.
 *  - Prompts sequentially per dirty map ("Map i of N") via
 *    IFeedbackSink::requestChoice (ModalPriority::Front), focusing each tab as
 *    the user decides on it.
 *  - Any cancel or save failure aborts the entire flow with ZERO tabs closed.
 *  - Commits strictly post-render inside processDeferredCommit().
 */
class CloseFlowCoordinator {
public:
  using SessionID = EditorSession::SessionID;

  enum class State : uint8_t {
    Idle,
    PromptingMaps,
    SavingMap,
    ReadyToCommit,
  };

  enum class Intent : uint8_t {
    None,
    CloseTab,
    CloseAllMaps,
    ClientSwitch,
    EditorWindowClose,
    ExitApplication,
  };

  struct ActionHooks {
    std::function<void(SessionID, std::function<void(bool saved)>)>
        save_session_async;
    std::function<void(int tab_index)> focus_tab;
    std::function<void()> close_properties_dialogs;
    std::function<void()> close_client_config_dialog;
    std::function<void(uint32_t target_client_index)> commit_workspace_close;
    std::function<void()> quit_application;
    std::function<bool()> is_operation_blocking;
  };

  struct Dependencies {
    MapTabManager *tab_manager = nullptr;
    SessionLifecycleManager *session_lifecycle = nullptr;
    AppStateManager *state_manager = nullptr;
    const Services::ClientVersionRegistry *version_registry = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback_sink = nullptr;
    ActionHooks hooks{};
  };

  explicit CloseFlowCoordinator(Dependencies deps);
  ~CloseFlowCoordinator() = default;

  void setActionHooks(ActionHooks hooks);

  CloseFlowCoordinator(const CloseFlowCoordinator &) = delete;
  CloseFlowCoordinator &operator=(const CloseFlowCoordinator &) = delete;

  // === Entry points ===
  void requestCloseTab(SessionID session_id);
  void requestCloseTabByIndex(int tab_index);
  void requestCloseAllMaps();
  void requestClientSwitch(std::optional<uint32_t> target_client_index);
  void requestEditorWindowClose();
  void requestWindowClose();
  void requestExit();

  // === Post-render commit & cancellation ===
  void processDeferredCommit();
  void cancel();

  // === Queries ===
  [[nodiscard]] State state() const noexcept { return state_; }
  [[nodiscard]] bool isActive() const noexcept { return state_ != State::Idle; }
  [[nodiscard]] bool isTabMutationFrozen() const noexcept {
    return state_ != State::Idle;
  }

private:
  [[nodiscard]] bool rejectIfOperationBlocking() const;
  [[nodiscard]] bool validateTargetClientPreflight(
      uint32_t target_client_index,
      Core::UserFeedback::ModalPriority alert_priority) const;
  void beginFlow(Intent intent, std::optional<SessionID> target_session,
                 std::optional<uint32_t> target_client, bool effective_exit);
  void advanceDirtyMapPrompts();
  void abortFlow();
  void resetFlowState() noexcept;
  [[nodiscard]] int findTabIndexForSession(SessionID session_id) const noexcept;

  Dependencies deps_;

  State state_ = State::Idle;
  Intent intent_ = Intent::None;
  std::optional<SessionID> target_session_id_;
  std::optional<uint32_t> target_client_index_;
  bool effective_exit_ = false;

  std::vector<SessionID> pending_dirty_maps_;
  size_t current_dirty_map_index_ = 0;

  Core::ScopedOwner flow_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
