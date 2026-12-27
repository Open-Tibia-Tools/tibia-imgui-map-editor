#include "Presentation/Dialogs/TeleportPickCoordinator.h"

#include "Services/Properties/ContainerEditSession.h"
#include <vector>

namespace MapEditor::Presentation {

bool TeleportPickCoordinator::applyPickedDestination(
    const Domain::Position &pos, bool is_teleport_item,
    Services::Properties::ItemPropertyEdit &item_edit,
    Services::Properties::ContainerEditSession *container_session,
    Services::Properties::ValidationResult &validation) {
  if (!picking_ || !is_teleport_item) {
    return false;
  }
  item_edit.teleport_dest = pos;
  picking_ = false;
  std::erase_if(validation.issues,
                [](const Services::Properties::PropertyValidationIssue &issue) {
                  return issue.field == "teleport_dest";
                });
  if (container_session && container_session->isOpen()) {
    (void)container_session->setItemTeleportDestination(
        container_session->getActiveItemPath(), pos);
  }
  return true;
}

} // namespace MapEditor::Presentation
