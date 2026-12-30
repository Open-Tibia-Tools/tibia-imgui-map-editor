#pragma once

#include "Core/IAppStateQuery.h"

namespace MapEditor {

/**
 * Manages application state transitions.
 * Simplified 2-state machine: Startup <-> Editor
 *
 * Startup: StartupDialog shown, no map loaded
 * Editor: Map editing mode, at least one map open
 */
class AppStateManager : public Core::IAppStateQuery {
public:
  enum class State {
    Startup,
    Editor
  };

  AppStateManager() = default;
  ~AppStateManager() override = default;

  AppStateManager(const AppStateManager &) = delete;
  AppStateManager &operator=(const AppStateManager &) = delete;

  [[nodiscard]] State current() const noexcept { return current_state_; }
  [[nodiscard]] bool isInState(State s) const noexcept {
    return current_state_ == s;
  }
  [[nodiscard]] bool isInStartupState() const noexcept override {
    return current_state_ == State::Startup;
  }

  void transition(State new_state);

private:
  State current_state_ = State::Startup;
};

} // namespace MapEditor
