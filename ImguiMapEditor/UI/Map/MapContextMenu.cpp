#include "MapContextMenu.h"

#include "Core/IMapDocumentView.h"
#include "Core/INotificationSink.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/BulkSpawnOperations.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <imgui.h>
#include <string>

#include "MapContextMenuHelpers.h"

namespace MapEditor::UI {

MapContextMenu::MapContextMenu() = default;

void MapContextMenu::invalidateCandidatesCache() noexcept {
  for (auto &group : cached_candidates_) {
    group.clear();
  }
  candidates_cache_valid_ = false;
  candidates_cache_map_ = nullptr;
  candidates_cache_tile_ = nullptr;
  candidates_cache_item_ = nullptr;
  candidates_cache_sel_type_ = 0;
  candidates_cache_map_rev_ = 0;
  candidates_cache_map_epoch_ = 0;
  candidates_cache_brush_epoch_ = 0;
}

void MapContextMenu::invalidateBulkSpawnCache() noexcept {
  bulk_spawn_cache_valid_ = false;
  bulk_spawn_cache_map_ = nullptr;
  bulk_spawn_cache_sel_rev_ = 0;
  bulk_spawn_cache_map_epoch_ = 0;
  bulk_spawn_cache_map_rev_ = 0;
  cached_has_selected_spawn_ = false;
  cached_has_selected_monster_ = false;
}

void MapContextMenu::refreshBulkSpawnCache(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) noexcept {
  const Domain::ChunkedMap *map = document ? document->getMap() : nullptr;
  if (!map || !history) {
    invalidateBulkSpawnCache();
    return;
  }

  const auto &sel = history->getSelectionService();
  const uint64_t sel_rev = sel.getRevision();
  const uint64_t map_epoch = document->getMapMutationEpoch();
  const uint32_t map_rev = map->getRevision();
  if (bulk_spawn_cache_valid_ && bulk_spawn_cache_map_ == map &&
      bulk_spawn_cache_sel_rev_ == sel_rev &&
      bulk_spawn_cache_map_epoch_ == map_epoch &&
      bulk_spawn_cache_map_rev_ == map_rev) {
    return;
  }

  cached_has_selected_spawn_ =
      Services::Selection::BulkSpawnOperations::hasSelectedSpawn(*map, sel);
  cached_has_selected_monster_ =
      Services::Selection::BulkSpawnOperations::hasSelectedMonster(*map, sel);
  bulk_spawn_cache_map_ = map;
  bulk_spawn_cache_sel_rev_ = sel_rev;
  bulk_spawn_cache_map_epoch_ = map_epoch;
  bulk_spawn_cache_map_rev_ = map_rev;
  bulk_spawn_cache_valid_ = true;
}

void MapContextMenu::show(const Domain::Position &pos) {
  position_ = pos;
  is_open_ = true;
  pressed_submenu_header_id_ = 0;
  invalidateCandidatesCache();
  invalidateBulkSpawnCache();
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
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      pressed_submenu_header_id_ = 0;
    }
    ImGui::EndPopup();
  } else {
    is_open_ = false;
    pressed_submenu_header_id_ = 0;
    invalidateCandidatesCache();
    invalidateBulkSpawnCache();
  }
}

void MapContextMenu::renderClipboardActions(
    SessionContext session, Services::ClipboardService *clipboard) {
  const bool has_selection =
      session.history && !session.history->getSelectionService().isEmpty();
  const bool can_paste = clipboard && clipboard->canPaste();

  if (Utils::menuItemWithIcon(
          "Cut", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SCISSORS), "Ctrl+X",
          false, has_selection)) {
    if (clipboard && session.document && session.history) {
      const size_t count = clipboard->cut(*session.document, *session.history);
      Core::notifyInfo(notification_sink_, std::format("Cut {} tiles", count),
                       3000);
    }
  }

  if (Utils::menuItemWithIcon(
          "Copy", Utils::MenuVisualIcon::fromGlyph(ICON_FA_COPY), "Ctrl+C",
          false, has_selection)) {
    if (clipboard && session.document && session.history) {
      const size_t count = clipboard->copy(*session.document, *session.history);
      Core::notifyInfo(notification_sink_,
                       std::format("Copied {} tiles", count), 3000);
    }
  }

  const std::string pos_str = std::format("{}, {}, {}", position_.x,
                                          position_.y,
                                          static_cast<int>(position_.z));

  if (Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT), nullptr,
          false, has_selection)) {
    copyTextToClipboard(pos_str, "Position copied to clipboard!",
                        notification_sink_);
  }

  if (Utils::menuItemWithIcon(
          "Paste", Utils::MenuVisualIcon::fromGlyph(ICON_FA_PASTE), "Ctrl+V",
          false, can_paste)) {
    if (clipboard && session.paste) {
      const size_t count = clipboard->paste(*session.paste);
      Core::notifySuccess(notification_sink_,
                          std::format("Pasted {} tiles", count));
    }
  }

  if (Utils::menuItemWithIcon(
          "Delete", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH), "Del",
          false, has_selection)) {
    if (session.history) {
      session.history->deleteSelection();
      Core::notifyWarning(notification_sink_, "Deleted selection");
    }
  }

  if (has_selection && replace_selected_tiles_callback_) {
    if (Utils::menuItemWithIcon(
            "Replace tiles...",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_WAND_MAGIC_SPARKLES))) {
      replace_selected_tiles_callback_();
    }
  }

  if (has_selection && fill_selection_label_callback_ &&
      fill_selection_callback_) {
    const std::string fillLabel = fill_selection_label_callback_();
    if (!fillLabel.empty() &&
        Utils::menuItemWithIcon(
            fillLabel.c_str(),
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILL_DRIP))) {
      fill_selection_callback_();
    }
  }

  if (has_selection) {
    refreshBulkSpawnCache(session.document, session.history);
    if (cached_has_selected_spawn_ && change_spawn_size_callback_) {
      if (Utils::menuItemWithIcon(
              "Change spawn size...",
              Utils::MenuVisualIcon::fromGlyph(ICON_FA_FIRE))) {
        change_spawn_size_callback_();
      }
      Utils::SetTooltipOnHover("Change radius of all selected spawns");
    }
    if (cached_has_selected_monster_ && change_spawn_timer_callback_) {
      if (Utils::menuItemWithIcon(
              "Change spawn timer...",
              Utils::MenuVisualIcon::fromGlyph(ICON_FA_CLOCK))) {
        change_spawn_timer_callback_();
      }
      Utils::SetTooltipOnHover("Change respawn timer of all selected monsters");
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

  if (Utils::menuItemWithIcon(
          "Properties", Utils::MenuVisualIcon::fromGlyph(ICON_FA_GEAR), nullptr,
          false, can_open_properties)) {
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

  if (Utils::menuItemWithIcon(
          "Browse Field",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS),
          "Double Click", false, current_tile_ != nullptr)) {
    if (browse_tile_callback_) {
      browse_tile_callback_(browse_item_id);
    }
  }
}

} // namespace MapEditor::UI
