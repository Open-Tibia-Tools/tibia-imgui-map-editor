#pragma once

#include "Core/IMapDocumentView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Selection/SelectionService.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace MapEditor::Services::Properties::Detail {

inline void refreshSelectionServerId(Services::Selection::SelectionService *sel,
                                     const Domain::Tile &tile,
                                     const Domain::Item *item,
                                     uint16_t new_sid) {
  if (!sel || !item) return;
  const Domain::Position &pos = tile.getPosition();
  if (tile.getGround() == item) {
    const Domain::Selection::EntityId id{pos, Domain::Selection::EntityType::Ground, 0};
    if (sel->isSelected(id)) {
      sel->removeEntity(id);
      sel->addEntity(Domain::Selection::SelectionEntry::forGround(pos, new_sid));
    }
    return;
  }
  const auto &items = tile.getItems();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].get() == item) {
      const auto idx = static_cast<uint32_t>(i);
      const Domain::Selection::EntityId id{pos, Domain::Selection::EntityType::Item, idx};
      if (sel->isSelected(id)) {
        sel->removeEntity(id);
        sel->addEntity(Domain::Selection::SelectionEntry::forItem(pos, idx, new_sid));
      }
      return;
    }
  }
}

template <typename MutateFn>
[[nodiscard]] inline PropertyApplyResult commitSingleTile(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection, Domain::Tile &tile,
    const Domain::Position &pos, const std::string &label,
    Domain::History::ActionType type, MutateFn &&mutate) {
  if (history) {
    history->beginOperation(label, type, selection);
    history->recordTileBefore(pos, &tile);
  }
  if (!mutate()) {
    if (history) history->cancelOperation();
    return {.applied = false, .target_missing = false};
  }
  tile.markDirty();
  map.markChanged();
  if (history) history->endOperation(&map, selection);
  return {.applied = true, .target_missing = false, .mutated_positions = {pos}};
}

template <typename Fn>
[[nodiscard]] inline PropertyApplyResult
applyWithDocument(Core::IMapDocumentView &document, Fn &&fn) {
  Domain::ChunkedMap *map = document.getMap();
  if (!map) return {.applied = false, .target_missing = true};
  PropertyApplyResult result = fn(*map);
  if (result.applied && !result.mutated_positions.empty()) {
    document.notifyTilesMutated(result.mutated_positions);
  }
  return result;
}

[[nodiscard]] inline const Domain::ItemDefinitionStore *
getItemStore(const Core::IMapDocumentView &document) noexcept {
  const auto *client = document.getClientData();
  return client ? &client->getItemDefinitionStore() : nullptr;
}

} // namespace MapEditor::Services::Properties::Detail
