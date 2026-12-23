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

void MapContextMenu::renderItemActions(AppLogic::EditorSession *session) {
  if (!has_single_selection_context_ || !current_tile_) {
    return;
  }

  const auto *active_item = getActiveItem(
      current_tile_, getTopSelectedItem(session, current_tile_, position_));
  const auto *selected_item = selected_item_ ? selected_item_ : active_item;
  Domain::Item *mutable_selected_item =
      getMutableActiveItem(session, position_, selected_item);
  const auto *client_data = session ? session->getClientData() : nullptr;
  const auto *selected_type = selected_item ? (selected_item->getType() ? selected_item->getType() : (client_data ? client_data->getItemTypeByServerId(selected_item->getServerId()) : nullptr)) : nullptr;
  const bool can_rotate =
      selected_item &&
      ((can_rotate_item_callback_ &&
        can_rotate_item_callback_(position_, selected_item)) ||
       (selected_type && selected_type->rotateTo != 0));
  const auto door_state =
      door_state_callback_ ? door_state_callback_(position_, selected_item)
                           : std::nullopt;
  const bool can_switch_door =
      selected_item &&
      (can_switch_door_callback_ &&
       can_switch_door_callback_(position_, selected_item));
  const bool has_name = selected_type && !selected_type->name.empty();
  const auto *destination =
      selected_item ? selected_item->getTeleportDestination() : nullptr;
  const bool has_spawn = current_tile_->hasSpawn();
  const bool has_creature = current_tile_->hasCreature();

  if (!selected_item && !has_spawn && !has_creature) {
    return;
  }

  if (selected_item &&
      ImGui::MenuItem(ICON_FA_TAG " Copy Server ID")) {
    copyTextToClipboard(std::to_string(selected_item->getServerId()),
                        "Item ID copied to clipboard!");
  }

  if (selected_item &&
      ImGui::MenuItem(ICON_FA_ID_CARD " Copy Item Client ID")) {
    copyTextToClipboard(std::to_string(selected_item->getClientId()),
                        "Item client ID copied to clipboard!");
  }

  if (selected_item && has_name &&
      ImGui::MenuItem(ICON_FA_FILE_LINES " Copy Item Name")) {
    copyTextToClipboard(selected_type->name, "Item name copied to clipboard!");
  }

  if (can_rotate && ImGui::MenuItem(ICON_FA_ROTATE_RIGHT " Rotate Item")) {
    if (rotate_item_callback_ &&
        rotate_item_callback_(position_, selected_item)) {
      if (session) {
        session->setModified(true);
      }
    } else if (mutable_selected_item && selected_type &&
               selected_type->rotateTo != 0) {
      mutable_selected_item->setServerId(selected_type->rotateTo);
      if (session && session->getMap()) {
        if (auto *tile = session->getMap()->getTile(position_)) {
          tile->markDirty();
        }
      }
      if (session) {
        session->setModified(true);
      }
    }
  }

  const char *doorActionLabel = ICON_FA_DOOR_OPEN " Switch Door";
  if (door_state.has_value()) {
    doorActionLabel = *door_state ? ICON_FA_DOOR_CLOSED " Close Door"
                                  : ICON_FA_DOOR_OPEN " Open Door";
  }

  if (ImGui::MenuItem(doorActionLabel, nullptr, false, can_switch_door)) {
    if (switch_door_callback_ &&
        switch_door_callback_(position_, selected_item)) {
      if (session) {
        session->setModified(true);
      }
    } else {
      Presentation::showWarning("Item is not a door", 2500);
    }
  }

  if (destination &&
      ImGui::MenuItem(ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE " Go To Destination")) {
    if (goto_callback_) {
      goto_callback_(*destination);
    }
  }
}

void MapContextMenu::renderNavigationActions() {
  // Integrated into renderItemActions to preserve wx menu order.
}

void MapContextMenu::renderBrushSelectionActions(
    AppLogic::EditorSession *session) {
  const bool callbacks_ready = static_cast<bool>(select_brush_callback_) &&
                               static_cast<bool>(can_select_brush_callback_);
  if (!callbacks_ready || !current_tile_ || !has_single_selection_context_) {
    return;
  }

  struct BrushOption {
    const char *label;
    BrushPickMode mode;
  };

  constexpr std::array brush_options{
      BrushOption{ICON_FA_DRAGON " Select Creature", BrushPickMode::Creature},
      BrushOption{ICON_FA_FIRE " Select Spawn", BrushPickMode::Spawn},
      BrushOption{ICON_FA_CUBE " Select RAW", BrushPickMode::Raw},
      BrushOption{ICON_FA_DUNGEON " Select Wallbrush", BrushPickMode::Wall},
      BrushOption{ICON_FA_PAINT_ROLLER " Select Wall Decoration", BrushPickMode::WallDecoration},
      BrushOption{ICON_FA_RUG " Select Carpetbrush", BrushPickMode::Carpet},
      BrushOption{ICON_FA_TABLE " Select Tablebrush", BrushPickMode::Table},
      BrushOption{ICON_FA_TREE " Select Doodadbrush", BrushPickMode::Doodad},
      BrushOption{ICON_FA_DOOR_CLOSED " Select Doorbrush", BrushPickMode::Door},
      BrushOption{ICON_FA_LAYER_GROUP " Select Groundbrush", BrushPickMode::Ground},
      BrushOption{ICON_FA_BOXES_STACKED " Select Collection", BrushPickMode::Collection},
      BrushOption{ICON_FA_HOUSE " Select House", BrushPickMode::House},
      BrushOption{ICON_FA_RIGHT_FROM_BRACKET " Select House Exit", BrushPickMode::HouseExit},
  };

  const auto brush_context = buildBrushMenuContext(session, current_tile_, position_);

  const auto can_select = [this, &brush_context](BrushPickMode mode) {
    const auto *preferredItem = getPreferredBrushItem(mode, brush_context);
    return shouldOfferBrushOption(mode, brush_context) &&
           can_select_brush_callback_(position_, preferredItem, mode);
  };

  const auto try_select_brush = [this, &brush_context](BrushPickMode mode) {
    const auto *preferredItem = getPreferredBrushItem(mode, brush_context);
    const auto selected_brush =
        select_brush_callback_(position_, preferredItem, mode);
    if (selected_brush.empty()) {
      Presentation::showWarning("No matching brush found for this tile", 2500);
      return;
    }

    Presentation::showSuccess("Selected brush: " + selected_brush, 2000);
  };

  const bool has_any = std::ranges::any_of(
      brush_options, [&can_select](const BrushOption &option) {
        return can_select(option.mode);
      });
  if (!has_any) {
    return;
  }

  for (const auto &option : brush_options) {
    if (can_select(option.mode) && ImGui::MenuItem(option.label)) {
      try_select_brush(option.mode);
    }
  }
}

} // namespace MapEditor::UI
