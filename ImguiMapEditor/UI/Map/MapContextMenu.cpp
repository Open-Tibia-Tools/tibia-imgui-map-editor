#include "MapContextMenu.h"

#include "Application/EditorSession.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/MapInstance.h"
#include "Presentation/NotificationHelper.h"
#include "Services/ClipboardService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <optional>
#include <ranges>
#include <sstream>

#include "MapContextMenuHelpers.h"

namespace MapEditor::UI {


MapContextMenu::MapContextMenu() = default;

void MapContextMenu::show(const Domain::Position &pos) {
  position_ = pos;
  is_open_ = true;
  ImGui::OpenPopup("MapContextMenu");
}

void MapContextMenu::render(AppLogic::EditorSession *session,
                            AppLogic::ClipboardService *clipboard,
                            PropertiesCallback on_properties,
                            GotoCallback on_goto) {
  properties_callback_ = on_properties;
  goto_callback_ = on_goto;

  if (!is_open_) {
    return;
  }

  current_tile_ = nullptr;
  selected_item_ = nullptr;
  has_single_selection_context_ = false;

  if (session && session->getMap()) {
    current_tile_ = session->getMap()->getTile(position_);
    selected_item_ = getSelectedContextItem(session, position_);
    const auto selected_positions = session->getSelectionService().getPositions();
    has_single_selection_context_ =
        selected_positions.empty() ||
        (selected_positions.size() == 1 && selected_positions.front() == position_);
  }

  if (ImGui::BeginPopup("MapContextMenu")) {
    renderClipboardActions(session, clipboard);
    renderItemActions(session);
    renderBrushSelectionActions(session);
    renderTileActions(session);
    ImGui::EndPopup();
  } else {
    is_open_ = false;
  }
}

void MapContextMenu::renderClipboardActions(
    AppLogic::EditorSession *session, AppLogic::ClipboardService *clipboard) {
  const bool has_selection =
      session && !session->getSelectionService().isEmpty();
  const bool can_paste = clipboard && clipboard->canPaste();

  if (ImGui::MenuItem(ICON_FA_SCISSORS " Cut", "Ctrl+X", false,
                      has_selection)) {
    if (clipboard && session) {
      const size_t count = clipboard->cut(*session);
      Presentation::showInfo("Cut " + std::to_string(count) + " tiles", 3000);
    }
  }

  if (ImGui::MenuItem(ICON_FA_COPY " Copy", "Ctrl+C", false, has_selection)) {
    if (clipboard && session) {
      const size_t count = clipboard->copy(*session);
      Presentation::showInfo("Copied " + std::to_string(count) + " tiles",
                             3000);
    }
  }

  std::ostringstream pos_str;
  pos_str << position_.x << ", " << position_.y << ", "
          << static_cast<int>(position_.z);

  if (ImGui::MenuItem(ICON_FA_LOCATION_DOT " Copy Position", nullptr, false,
                      has_selection)) {
    copyTextToClipboard(pos_str.str(), "Position copied to clipboard!");
  }

  if (ImGui::MenuItem(ICON_FA_PASTE " Paste", "Ctrl+V", false, can_paste)) {
    if (clipboard && session) {
      const size_t count = clipboard->paste(*session, position_);
      Presentation::showSuccess("Pasted " + std::to_string(count) + " tiles");
    }
  }

  if (ImGui::MenuItem(ICON_FA_TRASH " Delete", "Del", false, has_selection)) {
    if (session) {
      session->deleteSelection();
      Presentation::showWarning("Deleted selection");
    }
  }

  if (has_selection || can_paste) {
    ImGui::Separator();
  }
}

void MapContextMenu::renderTileActions(AppLogic::EditorSession *session) {
  if (!has_single_selection_context_ || !current_tile_) {
    return;
  }

  Domain::Item *mutable_selected_item =
      getMutableActiveItem(session, position_, selected_item_);
  const bool has_spawn = current_tile_->hasSpawn();
  const bool has_creature = current_tile_->hasCreature();
  const bool can_open_properties =
      (has_spawn && static_cast<bool>(spawn_properties_callback_)) ||
      (has_creature && static_cast<bool>(creature_properties_callback_)) ||
      (mutable_selected_item != nullptr &&
       static_cast<bool>(properties_callback_));
  const auto *active_item = getActiveItem(current_tile_, selected_item_);
  const uint16_t browse_item_id =
      active_item ? active_item->getServerId() : 0U;

  ImGui::Separator();

  if (ImGui::MenuItem(ICON_FA_GEAR " Properties", nullptr, false,
                      can_open_properties)) {
    if (has_spawn && spawn_properties_callback_) {
      spawn_properties_callback_(
          const_cast<Domain::Spawn *>(current_tile_->getSpawn()), position_);
    } else if (has_creature && creature_properties_callback_) {
      creature_properties_callback_(
          const_cast<Domain::Creature *>(current_tile_->getCreature()),
          current_tile_->getCreature()->name, position_);
    } else if (properties_callback_ && mutable_selected_item) {
      properties_callback_(mutable_selected_item);
    }
  }

  if (can_open_properties) {
    ImGui::Separator();
  }

  if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS " Browse Field",
                      "Double Click", false, current_tile_ != nullptr)) {
    if (browse_tile_callback_) {
      browse_tile_callback_(position_, browse_item_id);
    }
  }
}

} // namespace MapEditor::UI
