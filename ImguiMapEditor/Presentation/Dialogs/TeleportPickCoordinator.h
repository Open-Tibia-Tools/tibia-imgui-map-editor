#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <utility>

namespace MapEditor::Services::Properties {
class ContainerEditSession;
} // namespace MapEditor::Services::Properties

namespace MapEditor::Presentation {

/**
 * Owns FE-3 Teleport Eyedropper map-pick state and applies picked destinations
 * narrowly (updating ONLY teleport_dest without flushing unvalidated sibling
 * fields into ContainerEditSession).
 */
class TeleportPickCoordinator {
public:
  void reset() noexcept {
    picking_ = false;
    suppress_escape_this_frame_ = false;
  }

  [[nodiscard]] bool isPicking() const noexcept { return picking_; }

  void start(bool allowed) noexcept {
    if (allowed) {
      picking_ = true;
    }
  }

  void toggle(bool allowed) noexcept {
    if (picking_) {
      picking_ = false;
    } else if (allowed) {
      picking_ = true;
    }
  }

  void stop() noexcept { picking_ = false; }

  void cancelFromHotkey() noexcept {
    if (picking_) {
      picking_ = false;
      suppress_escape_this_frame_ = true;
    }
  }

  [[nodiscard]] bool consumeSuppressEscape() noexcept {
    return std::exchange(suppress_escape_this_frame_, false);
  }

  [[nodiscard]] bool applyPickedDestination(
      const Domain::Position &pos, bool is_teleport_item,
      Services::Properties::ItemPropertyEdit &item_edit,
      Services::Properties::ContainerEditSession *container_session,
      Services::Properties::ValidationResult &validation);

private:
  bool picking_ = false;
  bool suppress_escape_this_frame_ = false;
};

} // namespace MapEditor::Presentation
