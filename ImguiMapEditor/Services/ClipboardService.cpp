#include "ClipboardService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TileMetadataTransfer.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <span>
#include <unordered_map>

namespace MapEditor::Services {

namespace {

struct TileEntityGroup {
  bool has_ground = false;
  std::vector<uint32_t> item_indices;
  bool has_creature = false;
  bool has_spawn = false;
};

std::unordered_map<Domain::Position, TileEntityGroup> groupSelectionByTile(
    const std::vector<Domain::Selection::SelectionEntry> &entries) {
  using Domain::Selection::EntityType;
  std::unordered_map<Domain::Position, TileEntityGroup> groups;
  groups.reserve(entries.size());
  for (const auto &entry : entries) {
    if (!entry.isValid()) {
      continue;
    }
    auto &g = groups[entry.getPosition()];
    switch (entry.getType()) {
    case EntityType::Ground:
      g.has_ground = true;
      break;
    case EntityType::Item:
      g.item_indices.push_back(entry.getStackIndex());
      break;
    case EntityType::Creature:
      g.has_creature = true;
      break;
    case EntityType::Spawn:
      g.has_spawn = true;
      break;
    }
  }
  return groups;
}

bool isGroundTypedItem(const Domain::Item *item,
                       const Services::ClientDataService *client) noexcept {
  if (!item) {
    return false;
  }
  const Domain::ItemType *type = item->getType();
  if (!type && client) {
    type = client->getItemTypeByServerId(item->getServerId());
  }
  return type && type->isGround();
}

bool hasCutBorderizableContent(
    const Domain::ChunkedMap &map,
    const std::unordered_map<Domain::Position, TileEntityGroup> &groups,
    const ::MapEditor::Brushes::BrushRegistry *registry) {
  const auto *client = registry ? registry->getClientDataService() : nullptr;
  for (const auto &[pos, group] : groups) {
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    if (group.has_ground && tile->hasGround()) {
      return true;
    }
    for (uint32_t idx : group.item_indices) {
      if (idx >= tile->getItemCount()) {
        continue;
      }
      const Domain::Item *item = tile->getItem(idx);
      if (!item) {
        continue;
      }
      if (isGroundTypedItem(item, client)) {
        return true;
      }
      if (!registry) {
        continue;
      }
      if (::MapEditor::Brushes::Helpers::isItemAlignedStructure(item,
                                                                *registry)) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

ClipboardService::ClipboardService(Domain::CopyBuffer &buffer)
    : buffer_(buffer) {}

size_t ClipboardService::copy(const Core::IMapDocumentView &document,
                              const Core::ISessionHistoryView &history) {
  return copy(document.getMap(), history.getSelectionService());
}

size_t ClipboardService::copy(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService &selection) {
  if (!map || selection.isEmpty()) {
    return 0;
  }

  const Domain::Position origin = selection.getMinBound();
  auto groups = groupSelectionByTile(selection.getAllEntries());

  std::vector<Domain::CopyBuffer::CopiedTile> copied_tiles;
  copied_tiles.reserve(groups.size());
  std::vector<Domain::Position> copied_ground_positions;
  copied_ground_positions.reserve(groups.size());

  for (auto &[pos, group] : groups) {
    const Domain::Tile *src_tile = map->getTile(pos);
    if (!src_tile) {
      continue;
    }

    auto partial_tile = std::make_unique<Domain::Tile>(pos);

    // Explicit setGround() ensures unresolved ground items stay in ground_.
    bool copied_ground_metadata = false;
    if (group.has_ground && src_tile->hasGround()) {
      if (const Domain::Item *ground = src_tile->getGround()) {
        partial_tile->setGround(ground->clone());
        Services::TileMetadata::copyGroundMetadataToClipboard(*src_tile,
                                                              *partial_tile);
        copied_ground_positions.push_back(pos);
        copied_ground_metadata = true;
      }
    }

    // Collect items in ASCENDING stack_index order to preserve exact stack.
    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end());
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());

      const size_t item_count = src_tile->getItemCount();
      for (uint32_t idx : group.item_indices) {
        if (idx >= item_count) {
          continue;
        }
        if (const Domain::Item *item = src_tile->getItem(idx)) {
          const Domain::ItemType *type = item->getType();
          if (type && type->isGround() && !partial_tile->hasGround()) {
            partial_tile->setGround(item->clone());
            if (!copied_ground_metadata) {
              Services::TileMetadata::copyGroundMetadataToClipboard(
                  *src_tile, *partial_tile);
              copied_ground_positions.push_back(pos);
              copied_ground_metadata = true;
            }
          } else {
            partial_tile->addItemDirect(item->clone());
          }
        }
      }
    }

    if (group.has_creature && src_tile->hasCreature()) {
      if (const Domain::Creature *monster = src_tile->getMonster()) {
        auto copy_m = std::make_unique<Domain::Creature>(*monster);
        copy_m->deselect();
        partial_tile->setMonster(std::move(copy_m));
        partial_tile->setCreatureBrushId(false,
                                         src_tile->getCreatureBrushId(false));
      }
      if (const Domain::Creature *npc = src_tile->getNpc()) {
        auto copy_n = std::make_unique<Domain::Creature>(*npc);
        copy_n->deselect();
        partial_tile->setNpc(std::move(copy_n));
        partial_tile->setCreatureBrushId(true,
                                         src_tile->getCreatureBrushId(true));
      }
    }

    if (group.has_spawn && src_tile->hasSpawn()) {
      if (const Domain::Spawn *spawn = src_tile->getSpawn()) {
        auto copy_s = std::make_unique<Domain::Spawn>(*spawn);
        copy_s->deselect();
        partial_tile->setSpawn(std::move(copy_s));
        partial_tile->setSpawnBrushId(src_tile->getSpawnBrushId());
        partial_tile->setNpcSpawnBrushId(src_tile->getNpcSpawnBrushId());
      }
    }

    if (!partial_tile->isEmpty() || partial_tile->hasCreature() ||
        partial_tile->hasSpawn()) {
      const Domain::Position rel{pos.x - origin.x, pos.y - origin.y,
                                 static_cast<int16_t>(pos.z - origin.z)};
      copied_tiles.emplace_back(rel, std::move(partial_tile));
    }
  }

  buffer_.setTiles(std::move(copied_tiles));
  if (const auto *zone_store = map->getZoneStore();
      zone_store && !copied_ground_positions.empty()) {
    buffer_.setZonePayload(
        zone_store->extractClipboardPayload(copied_ground_positions, origin));
  } else {
    buffer_.setZonePayload(nullptr);
  }
  return buffer_.size();
}

size_t ClipboardService::cut(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history,
    std::vector<Domain::Position> *out_affected_tiles) {
  std::vector<Domain::Position> local_affected;
  std::vector<Domain::Position> *affected_ptr =
      out_affected_tiles ? out_affected_tiles : &local_affected;

  auto *map = document.getMap();
  auto &selection = history.getSelectionService();
  auto *bs = document.getBrushSystem();
  CutOptions opts{};
  if (map && bs && bs->getSettingsService().getAutoBorder()) {
    opts.borderize_cut = true;
    opts.brush_registry = &bs->getRegistry();
    const auto *client = document.getClientData()
                             ? document.getClientData()
                             : bs->getRegistry().getClientDataService();
    const bool selection_has_ground =
        Selection::SelectionActions::selectionHasGround(*map, selection,
                                                        client);
    opts.on_borderize_tiles =
        Selection::SelectionActions::makeBorderizeCallback(
            *map, *bs, &history.getHistoryManager(), affected_ptr,
            selection_has_ground);
  }

  const size_t prev_affected_size = affected_ptr->size();
  bool modified_any = false;
  const size_t count = cutImpl(map, selection, &history.getHistoryManager(),
                               affected_ptr, opts, &modified_any);
  if (modified_any) {
    if (affected_ptr->size() > prev_affected_size) {
      document.notifyTilesMutated(
          std::span<const Domain::Position>(*affected_ptr)
              .subspan(prev_affected_size));
    } else {
      document.setModified(true);
    }
  }
  return count;
}

size_t ClipboardService::cut(
    Domain::ChunkedMap *map, Services::Selection::SelectionService &selection,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_affected_tiles,
    const CutOptions &options) {
  return cutImpl(map, selection, history, out_affected_tiles, options, nullptr);
}

size_t ClipboardService::cutImpl(
    Domain::ChunkedMap *map, Services::Selection::SelectionService &selection,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_affected_tiles,
    const CutOptions &options, bool *out_modified) {
  if (out_modified) {
    *out_modified = false;
  }
  if (!map || selection.isEmpty()) {
    return 0;
  }

  const size_t copied_count = copy(map, selection);
  if (copied_count == 0) {
    return 0;
  }

  auto groups = groupSelectionByTile(selection.getAllEntries());
  if (groups.empty()) {
    return 0;
  }

  const bool will_borderize =
      options.borderize_cut && static_cast<bool>(options.on_borderize_tiles) &&
      hasCutBorderizableContent(*map, groups, options.brush_registry);

  std::vector<Domain::Position> cut_ground_positions;
  if (history) {
    history->beginOperation("Cut Selection",
                            Domain::History::ActionType::Delete, &selection);
    for (const auto &[pos, group] : groups) {
      if (will_borderize) {
        history->recordTileAndNeighborsBefore(map, pos);
      } else {
        history->recordTileBefore(pos, map->getTile(pos));
      }
      if (group.has_ground) {
        if (const auto *t = map->getTile(pos); t && t->hasGround()) {
          cut_ground_positions.push_back(pos);
        }
      }
    }
    if (!cut_ground_positions.empty()) {
      history->recordZonePositionsBefore(map, cut_ground_positions);
    }
  }

  std::vector<Domain::Position> cleared_zones;
  std::vector<Domain::Position> modified_positions;
  modified_positions.reserve(groups.size());
  bool modified_any = false;
  for (auto &[pos, group] : groups) {
    Domain::Tile *tile = map->getTile(pos);
    if (!tile) {
      continue;
    }

    bool tile_modified = false;

    if (group.has_ground && tile->hasGround()) {
      tile->removeGround();
      Services::TileMetadata::clearGroundMetadata(*map, *tile);
      cleared_zones.push_back(pos);
      tile_modified = true;
    }

    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end());
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());
      // Remove items in DESCENDING stack_index order so lower indices hold.
      for (size_t i = group.item_indices.size(); i-- > 0;) {
        if (group.item_indices[i] < tile->getItemCount()) {
          tile->removeItem(group.item_indices[i]);
          tile_modified = true;
        }
      }
    }

    if (group.has_creature && tile->hasCreature()) {
      tile->clearCreatures();
      tile_modified = true;
    }

    if (group.has_spawn && tile->hasSpawn()) {
      tile->removeSpawn();
      tile_modified = true;
    }

    if (tile_modified) {
      modified_any = true;
      modified_positions.push_back(pos);
    }
  }

  if (!cleared_zones.empty()) {
    if (auto *zone_store = map->getZoneStore()) {
      zone_store->clearPositions(cleared_zones);
    }
  }

  selection.clear();

  if (modified_any && will_borderize && !modified_positions.empty()) {
    options.on_borderize_tiles(modified_positions);
  }

  if (history) {
    if (modified_any) {
      history->endOperation(map, &selection);
    } else {
      history->cancelOperation();
    }
  }

  if (out_affected_tiles && !modified_positions.empty()) {
    if (will_borderize) {
      Utils::appendNeighborhoodInBounds(*map, modified_positions,
                                        *out_affected_tiles);
    } else {
      out_affected_tiles->insert(out_affected_tiles->end(),
                                 modified_positions.begin(),
                                 modified_positions.end());
    }
  }

  if (out_modified) {
    *out_modified = modified_any;
  }

  return copied_count;
}

size_t ClipboardService::paste(Core::ISessionPasteView &paste_view) {
  if (buffer_.empty()) {
    return 0;
  }

  paste_view.startPaste(buffer_.getTiles(), false, buffer_.getZonePayload());
  return buffer_.size();
}

size_t ClipboardService::pasteAt(
    Domain::ChunkedMap *map, Services::Selection::SelectionService *selection,
    Domain::History::HistoryManager *history,
    const Domain::Position &target_pos, const PasteOptions &options) const {
  PasteOptions effective = options;
  if (!effective.zone_payload) {
    effective.zone_payload = buffer_.getZonePayload();
  }
  return commitTiles(buffer_.getTiles(), map, selection, history, target_pos,
                     effective);
}

bool ClipboardService::canPaste() const { return !buffer_.empty(); }

int32_t ClipboardService::getClipboardWidth() const {
  return buffer_.getWidth();
}

int32_t ClipboardService::getClipboardHeight() const {
  return buffer_.getHeight();
}

} // namespace MapEditor::Services
