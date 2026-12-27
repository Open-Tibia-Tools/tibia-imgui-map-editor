#pragma once
#include "UI/Panels/NewMapPanel.h"
#include <functional>

namespace MapEditor {
namespace UI {

/**
 * Standalone modal dialog for creating new maps.
 * Uses NewMapPanel as the content component.
 *
 * Two-column layout:
 *   Left: Tier 1 (Map Name, Client Version, Server Family, 1-line Format
 *         Summary Bar, Map Size) + Tier 2 (collapsed Advanced Format Options)
 *   Right: Description (multi-line)
 *   Footer: Pattern A [Create Map] [Cancel]
 *
 * Tabs: OTBM (default), SEC (placeholder "Coming soon")
 */
class NewMapDialog {
public:
  using OnConfirmCallback = std::function<void(const NewMapPanel::State &)>;

  NewMapDialog() = default;

  void initialize(Services::ClientVersionRegistry *registry);

  void show();
  void render();

  [[nodiscard]] bool isVisible() const noexcept { return visible_; }
  [[nodiscard]] const NewMapPanel::State &getState() const noexcept {
    return state_;
  }
  [[nodiscard]] NewMapPanel::State &getStateMutable() noexcept {
    return state_;
  }

  void setOnConfirm(OnConfirmCallback callback) {
    on_confirm_ = std::move(callback);
  }

private:
  bool visible_ = false;
  NewMapPanel panel_;
  NewMapPanel::State state_;
  OnConfirmCallback on_confirm_;
};

} // namespace UI
} // namespace MapEditor
