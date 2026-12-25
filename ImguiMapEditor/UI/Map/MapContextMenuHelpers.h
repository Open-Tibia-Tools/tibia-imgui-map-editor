#pragma once

#include "MapContextMenu.h"
#include "Core/IMapDocumentView.h"
#include "Core/INotificationSink.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor::UI {


inline const Domain::Item *getTopItem(const Domain::Tile *tile) {
  if (!tile) {
    return nullptr;
  }

  if (!tile->getItems().empty()) {
    return tile->getItems().back().get();
  }

  return tile->getGround();
}

inline const Domain::Item *getSelectedContextItem(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history,
    const Domain::Position &position) {
  if (!document || !history || !document->getMap()) {
    return nullptr;
  }

  const Domain::Tile *tile = document->getMap()->getTile(position);
  if (!tile) {
    return nullptr;
  }

  const auto &selection = history->getSelectionService();
  const auto entries = selection.getEntriesAt(position);
  if (entries.size() != 1) {
    return nullptr;
  }

  const auto &entry = entries.front();
  if (entry.getType() == Domain::Selection::EntityType::Ground) {
    return tile->getGround();
  }
  if (entry.getType() == Domain::Selection::EntityType::Item) {
    const uint32_t stack_index = entry.getStackIndex();
    if (stack_index < tile->getItemCount()) {
      return tile->getItem(stack_index);
    }
  }

  return nullptr;
}

inline const Domain::Item *getActiveItem(const Domain::Tile *tile,
                                  const Domain::Item *selected_item) {
  if (selected_item) {
    return selected_item;
  }
  return getTopItem(tile);
}

inline const Domain::Item *getTopSelectedItem(
    const Core::ISessionHistoryView *history, const Domain::Tile *tile,
    const Domain::Position &position) {
  if (!history || !tile) {
    return nullptr;
  }

  const auto &selection = history->getSelectionService();
  if (!selection.hasSelectionAt(position)) {
    return nullptr;
  }

  const auto &items = tile->getItems();
  for (size_t i = items.size(); i > 0; --i) {
    const uint32_t idx = static_cast<uint32_t>(i - 1);
    if (items[idx] && selection.isItemSelected(position, idx)) {
      return items[idx].get();
    }
  }

  if (const auto *ground = tile->getGround();
      ground && selection.isGroundSelected(position)) {
    return ground;
  }

  return nullptr;
}

enum class SelectionContextType : uint8_t {
  None,
  Item,
  Ground,
  Creature,
  Spawn,
  Multiple,
};

inline SelectionContextType getSelectionContextType(
    const Core::ISessionHistoryView *history,
    const Domain::Position &position) {
  if (!history) {
    return SelectionContextType::None;
  }

  const auto entries = history->getSelectionService().getEntriesAt(position);
  if (entries.empty()) {
    return SelectionContextType::None;
  }
  if (entries.size() > 1) {
    return SelectionContextType::Multiple;
  }

  switch (entries.front().getType()) {
  case Domain::Selection::EntityType::Item:
    return SelectionContextType::Item;
  case Domain::Selection::EntityType::Ground:
    return SelectionContextType::Ground;
  case Domain::Selection::EntityType::Creature:
    return SelectionContextType::Creature;
  case Domain::Selection::EntityType::Spawn:
    return SelectionContextType::Spawn;
  }

  return SelectionContextType::None;
}

struct BrushMenuContext {
  const Domain::Tile *tile = nullptr;
  const Domain::Item *selected_item = nullptr;
  const Domain::Item *top_selected_item = nullptr;
  const Domain::Item *active_item = nullptr;
  const Domain::Item *ground_item = nullptr;
  SelectionContextType selection_type = SelectionContextType::None;
};

inline BrushMenuContext buildBrushMenuContext(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history, const Domain::Tile *tile,
    const Domain::Position &position) {
  const auto *selectedItem = getSelectedContextItem(document, history, position);
  const auto *topSelectedItem = getTopSelectedItem(history, tile, position);
  return {.tile = tile,
          .selected_item = selectedItem,
          .top_selected_item = topSelectedItem,
          .active_item = getActiveItem(tile, topSelectedItem ? topSelectedItem
                                                             : selectedItem),
          .ground_item = tile ? tile->getGround() : nullptr,
          .selection_type = getSelectionContextType(history, position)};
}

inline const Domain::Item *getPreferredBrushItem(BrushPickMode mode,
                                          const BrushMenuContext &context) {
  switch (mode) {
  case BrushPickMode::Raw:
  case BrushPickMode::Ground:
  case BrushPickMode::Wall:
  case BrushPickMode::WallDecoration:
  case BrushPickMode::Door:
  case BrushPickMode::Carpet:
  case BrushPickMode::Border:
  case BrushPickMode::Table:
  case BrushPickMode::Doodad:
  case BrushPickMode::Collection:
    return context.active_item;
  case BrushPickMode::Smart:
  case BrushPickMode::Creature:
  case BrushPickMode::Spawn:
  case BrushPickMode::House:
  case BrushPickMode::HouseExit:
  case BrushPickMode::Waypoint:
  case BrushPickMode::OptionalBorder:
  case BrushPickMode::ProtectionZone:
  case BrushPickMode::NoPvp:
  case BrushPickMode::NoLogout:
  case BrushPickMode::PvpZone:
    return nullptr;
  }

  return nullptr;
}

inline bool shouldOfferBrushOption(BrushPickMode mode,
                            const BrushMenuContext &context) {
  if (!context.tile) {
    return false;
  }

  switch (mode) {
  case BrushPickMode::Creature:
    return context.selection_type == SelectionContextType::Creature ||
           context.tile->hasCreature();
  case BrushPickMode::Spawn:
    return context.selection_type == SelectionContextType::Spawn ||
           context.tile->hasSpawn();
  case BrushPickMode::House:
    return context.tile->isHouseTile();
  case BrushPickMode::HouseExit:
    return true;
  case BrushPickMode::Border:
    return !context.tile->getItems().empty();
  case BrushPickMode::Raw:
  case BrushPickMode::Wall:
  case BrushPickMode::WallDecoration:
  case BrushPickMode::Carpet:
  case BrushPickMode::Table:
  case BrushPickMode::Doodad:
  case BrushPickMode::Door:
  case BrushPickMode::Ground:
  case BrushPickMode::Collection:
    return true;
  case BrushPickMode::Smart:
  case BrushPickMode::Waypoint:
  case BrushPickMode::OptionalBorder:
  case BrushPickMode::ProtectionZone:
  case BrushPickMode::NoPvp:
  case BrushPickMode::NoLogout:
  case BrushPickMode::PvpZone:
    return false;
  }

  return false;
}

inline Domain::Item *getMutableActiveItem(Core::IMapDocumentView *document,
                                   const Domain::Position &position,
                                   const Domain::Item *preferred_item,
                                   bool fallback_to_top = false) {
  if (!document || !document->getMap()) {
    return nullptr;
  }

  auto *tile = document->getMap()->getTile(position);
  if (!tile) {
    return nullptr;
  }

  if (preferred_item) {
    if (tile->getGround() == preferred_item) {
      return tile->getGround();
    }

    for (const auto &item : tile->getItems()) {
      if (item.get() == preferred_item) {
        return item.get();
      }
    }
  }

  if (!fallback_to_top) {
    return nullptr;
  }

  if (!tile->getItems().empty()) {
    return tile->getItems().back().get();
  }

  return tile->getGround();
}

inline void copyTextToClipboard(const std::string &text,
                                std::string_view success_message,
                                Core::INotificationSink *notification_sink) {
  ImGui::SetClipboardText(text.c_str());
  Core::notifySuccess(notification_sink, success_message);
}

struct ContextSearchTarget {
  uint32_t item_server_id = 0;
  std::string_view creature_name;

  [[nodiscard]] bool hasItem() const noexcept { return item_server_id != 0u; }
  [[nodiscard]] bool hasCreature() const noexcept {
    return !creature_name.empty();
  }
};

[[nodiscard]] inline ContextSearchTarget resolveContextSearchTarget(
    const Domain::Tile *tile, const Domain::Item *selected_item,
    SelectionContextType selection_type) noexcept {
  ContextSearchTarget target{};
  const bool explicit_creature =
      selection_type == SelectionContextType::Creature;
  const bool explicit_item_or_ground =
      selection_type == SelectionContextType::Item ||
      selection_type == SelectionContextType::Ground;

  if (!explicit_creature && selected_item != nullptr &&
      selected_item->getServerId() != 0u) {
    target.item_server_id = selected_item->getServerId();
  }

  if (!explicit_item_or_ground && tile != nullptr && tile->hasCreature()) {
    if (const Domain::Creature *creature = tile->getCreature();
        creature != nullptr && !creature->name.empty()) {
      target.creature_name = creature->name;
    }
  }
  return target;
}


} // namespace MapEditor::UI
