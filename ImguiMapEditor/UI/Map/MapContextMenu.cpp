#include "MapContextMenu.h"

#include "Core/IMapDocumentView.h"
#include "Core/INotificationSink.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClipboardService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <optional>
#include <ranges>

#include "MapContextMenuHelpers.h"

namespace MapEditor::UI {


MapContextMenu::MapContextMenu() = default;

void MapContextMenu::invalidateGroundCandidatesCache() noexcept {
  ground_candidates_.clear();
  ground_candidates_valid_ = false;
  ground_candidates_tile_ = nullptr;
  ground_candidates_item_ = nullptr;
  ground_candidates_map_rev_ = 0;
}

void MapContextMenu::show(const Domain::Position &pos) {
  position_ = pos;
  is_open_ = true;
  invalidateGroundCandidatesCache();
  ImGui::OpenPopup("MapContextMenu");
}

void MapContextMenu::render(SessionContext session,
                            Services::ClipboardService *clipboard,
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

  if (session.document && session.document->getMap()) {
    current_tile_ = session.document->getMap()->getTile(position_);
    selected_item_ =
        getSelectedContextItem(session.document, session.history, position_);
    if (session.history) {
      const auto &sel = session.history->getSelectionService();
      const size_t selected_tile_count = sel.getUniqueTileCount();
      has_single_selection_context_ =
          selected_tile_count == 0u ||
          (selected_tile_count == 1u && sel.hasSelectionAt(position_));
    }
  }

  if (ImGui::BeginPopup("MapContextMenu")) {
    renderClipboardActions(session, clipboard);
    renderItemActions(session.document, session.history);
    renderBrushSelectionActions(session.document, session.history);
    renderTileActions(session.document, session.history);
    ImGui::EndPopup();
  } else {
    is_open_ = false;
    invalidateGroundCandidatesCache();
  }
}

void MapContextMenu::renderClipboardActions(
    SessionContext session, Services::ClipboardService *clipboard) {
  const bool has_selection =
      session.history && !session.history->getSelectionService().isEmpty();
  const bool can_paste = clipboard && clipboard->canPaste();

  if (ImGui::MenuItem(ICON_FA_SCISSORS " Cut", "Ctrl+X", false,
                      has_selection)) {
    if (clipboard && session.document && session.history) {
      const size_t count = clipboard->cut(*session.document, *session.history);
      Core::notifyInfo(notification_sink_, std::format("Cut {} tiles", count),
                       3000);
    }
  }

  if (ImGui::MenuItem(ICON_FA_COPY " Copy", "Ctrl+C", false, has_selection)) {
    if (clipboard && session.document && session.history) {
      const size_t count = clipboard->copy(*session.document, *session.history);
      Core::notifyInfo(notification_sink_,
                       std::format("Copied {} tiles", count), 3000);
    }
  }

  const std::string pos_str = std::format("{}, {}, {}", position_.x,
                                          position_.y,
                                          static_cast<int>(position_.z));

  if (ImGui::MenuItem(ICON_FA_LOCATION_DOT " Copy Position", nullptr, false,
                      has_selection)) {
    copyTextToClipboard(pos_str, "Position copied to clipboard!",
                        notification_sink_);
  }

  if (ImGui::MenuItem(ICON_FA_PASTE " Paste", "Ctrl+V", false, can_paste)) {
    if (clipboard && session.paste) {
      const size_t count = clipboard->paste(*session.paste, position_);
      Core::notifySuccess(notification_sink_,
                          std::format("Pasted {} tiles", count));
    }
  }

  if (ImGui::MenuItem(ICON_FA_TRASH " Delete", "Del", false, has_selection)) {
    if (session.history) {
      session.history->deleteSelection();
      Core::notifyWarning(notification_sink_, "Deleted selection");
    }
  }

  if (has_selection && fill_selection_label_callback_ &&
      fill_selection_callback_) {
    const std::string fillLabel = fill_selection_label_callback_();
    if (!fillLabel.empty()) {
      const std::string itemLabel = std::string(ICON_FA_FILL_DRIP " ") + fillLabel;
      if (ImGui::MenuItem(itemLabel.c_str())) {
        fill_selection_callback_();
      }
    }
  }

  if (has_selection || can_paste) {
    ImGui::Separator();
  }
}

void MapContextMenu::renderTileActions(
    Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) {
  if (!document || !document->getMap() || !has_single_selection_context_ ||
      !current_tile_) {
    return;
  }

  Domain::Tile *mutable_tile = document->getMap()->getTile(position_);
  const auto selection_type = getSelectionContextType(history, position_);
  Domain::Item *mutable_selected_item =
      getMutableActiveItem(document, position_, selected_item_,
                           selection_type == SelectionContextType::None);
  const bool has_spawn = mutable_tile && mutable_tile->hasSpawn();
  const bool has_creature = mutable_tile && mutable_tile->hasCreature();
  const bool item_or_ground_selected =
      selection_type == SelectionContextType::Item ||
      selection_type == SelectionContextType::Ground;
  const bool can_open_properties =
      (item_or_ground_selected && mutable_selected_item != nullptr &&
       static_cast<bool>(properties_callback_)) ||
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
    if (item_or_ground_selected && properties_callback_ &&
        mutable_selected_item) {
      properties_callback_(mutable_selected_item, position_);
    } else if (selection_type == SelectionContextType::Creature &&
               has_creature && creature_properties_callback_) {
      creature_properties_callback_(mutable_tile->getCreature(),
                                    mutable_tile->getCreature()->name,
                                    position_);
    } else if (has_spawn && spawn_properties_callback_) {
      spawn_properties_callback_(mutable_tile->getSpawn(), position_);
    } else if (has_creature && creature_properties_callback_) {
      creature_properties_callback_(mutable_tile->getCreature(),
                                    mutable_tile->getCreature()->name,
                                    position_);
    } else if (properties_callback_ && mutable_selected_item) {
      properties_callback_(mutable_selected_item, position_);
    }
  }

  if (can_open_properties) {
    ImGui::Separator();
  }

  if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS " Browse Field",
                      "Double Click", false, current_tile_ != nullptr)) {
    if (browse_tile_callback_) {
      browse_tile_callback_(browse_item_id);
    }
  }
}

} // namespace MapEditor::UI
