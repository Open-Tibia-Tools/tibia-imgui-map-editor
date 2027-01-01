#include "EditorSession.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Preview/PastePreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include "Domain/TileMetadataTransfer.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <functional>
#include <ranges>
#include <unordered_map>
#include <vector>

namespace MapEditor::AppLogic {

namespace {

struct TileDeleteGroup {
  bool delete_ground = false;
  std::vector<uint32_t> item_indices;
  bool delete_creature = false;
  bool delete_spawn = false;
};

struct DeleteBorderizeFlags {
  bool any_borderizable = false;
  bool has_ground = false;
};

std::unordered_map<Domain::Position, TileDeleteGroup> groupDeleteEntries(
    const std::vector<Domain::Selection::SelectionEntry> &entries) {
  using Domain::Selection::EntityType;
  std::unordered_map<Domain::Position, TileDeleteGroup> groups;
  groups.reserve(entries.size());

  for (const auto &entry : entries) {
    if (!entry.isValid()) {
      continue;
    }
    auto &group = groups[entry.getPosition()];
    switch (entry.getType()) {
    case EntityType::Ground:
      group.delete_ground = true;
      break;
    case EntityType::Item:
      group.item_indices.push_back(entry.getStackIndex());
      break;
    case EntityType::Creature:
      group.delete_creature = true;
      break;
    case EntityType::Spawn:
      group.delete_spawn = true;
      break;
    }
  }
  return groups;
}

bool isGroundTypedItem(const Domain::Item *item,
                       const Domain::IClientDataProvider *client) noexcept {
  if (!item) {
    return false;
  }
  const Domain::ItemType *type = item->getType();
  if (!type && client) {
    type = client->getItemTypeByServerId(item->getServerId());
  }
  return type && type->isGround();
}

DeleteBorderizeFlags inspectDeletedBorderizableContent(
    const Domain::ChunkedMap &map,
    const std::unordered_map<Domain::Position, TileDeleteGroup> &groups,
    const Brushes::BrushRegistry &registry,
    const Domain::IClientDataProvider *client) {
  DeleteBorderizeFlags flags;
  for (const auto &[pos, group] : groups) {
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    if (group.delete_ground && tile->hasGround()) {
      flags.has_ground = true;
      flags.any_borderizable = true;
    }
    for (uint32_t idx : group.item_indices) {
      if (idx >= tile->getItemCount()) {
        continue;
      }
      const auto *item = tile->getItem(idx);
      if (!item) {
        continue;
      }
      if (isGroundTypedItem(item, client)) {
        flags.has_ground = true;
        flags.any_borderizable = true;
        continue;
      }
      if (flags.any_borderizable) {
        continue;
      }
      if (Brushes::Helpers::isItemAlignedStructure(item, registry)) {
        flags.any_borderizable = true;
      }
    }
    if (flags.has_ground && flags.any_borderizable) {
      break;
    }
  }
  return flags;
}

void applyTileDeleteGroups(
    Domain::ChunkedMap &map,
    std::unordered_map<Domain::Position, TileDeleteGroup> &groups) {
  for (auto &[pos, group] : groups) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }

    if (group.delete_ground && tile->hasGround()) {
      tile->removeGround();
      Domain::TileMetadata::clearGroundMetadata(map, *tile);
    }

    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end(),
                std::greater<uint32_t>{});
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());
      for (uint32_t idx : group.item_indices) {
        if (idx < tile->getItemCount()) {
          tile->removeItem(idx);
        }
      }
    }

    if (group.delete_creature && tile->hasCreature()) {
      tile->clearCreatures();
    }

    if (group.delete_spawn && tile->hasSpawn()) {
      tile->removeSpawn();
    }
  }
}

} // namespace

EditorSession::EditorSession(std::unique_ptr<Domain::MapInstance> document,
                             SessionID session_id,
                             const Services::ClientDataService *client_data)
    : document_(std::move(document)),
      selection_service_(
          std::make_unique<Services::Selection::SelectionService>()),
      client_data_(client_data), session_id_(session_id) {}

EditorSession::~EditorSession() = default;

void EditorSession::selectRegion(int32_t min_x, int32_t min_y, int32_t max_x,
                                 int32_t max_y, int16_t z) {
  if (auto *map = getMap()) {
    selection_service_->selectRegion(map, min_x, min_y, max_x, max_y, z,
                                     Domain::Selection::SelectionFilter::all());
  }
}

void EditorSession::clearSelection() { selection_service_->clear(); }

void EditorSession::notifyTilesMutated(
    std::span<const Domain::Position> positions) {
  if (positions.empty()) {
    return;
  }
  ++map_mutation_epoch_;
  reconcileSearchResults(positions);
  updateUniquenessIndexForTiles(positions);
  if (document_) {
    document_->setModified(true);
  }
  if (on_tiles_mutated_callback_) {
    on_tiles_mutated_callback_(positions);
  }
}

void EditorSession::notifyTilesVisualRollback(
    std::span<const Domain::Position> positions) {
  if (positions.empty()) {
    return;
  }
  reconcileSearchResults(positions);
  updateUniquenessIndexForTiles(positions);
  if (on_tiles_mutated_callback_) {
    on_tiles_mutated_callback_(positions);
  }
}

void EditorSession::updateUniquenessIndexForTiles(
    std::span<const Domain::Position> positions) {
  if (positions.empty() || !uniqueness_index_.isBuilt()) {
    return;
  }
  if (const Domain::ChunkedMap *map = getMap()) {
    uniqueness_index_.onTilesMutated(*map, positions);
  }
}

void EditorSession::reconcileSearchResults(
    std::span<const Domain::Position> positions) {
  const Domain::ChunkedMap *map = getMap();
  if (!map || positions.empty()) {
    return;
  }
  const Domain::ItemDefinitionStore *item_store =
      client_data_ ? &client_data_->getItemDefinitionStore() : nullptr;
  search_live_tracker_.reconcileMutatedTiles(search_state_, *map, item_store,
                                             client_data_, positions);
}

void EditorSession::reconcileTrackedSearchResults() {
  const Domain::ChunkedMap *map = getMap();
  if (!map) {
    return;
  }
  const Domain::ItemDefinitionStore *item_store =
      client_data_ ? &client_data_->getItemDefinitionStore() : nullptr;
  search_live_tracker_.reconcileTrackedEntries(search_state_, *map, item_store,
                                               client_data_);
}

void EditorSession::deleteSelection() {
  auto *map = getMap();
  if (!map || selection_service_->isEmpty()) {
    return;
  }

  const auto entries = selection_service_->getAllEntries();
  if (entries.empty()) {
    return;
  }

  auto groups = groupDeleteEntries(entries);
  if (groups.empty()) {
    selection_service_->clear();
    return;
  }

  std::vector<Domain::Position> affected_positions;
  std::vector<Domain::Position> deleted_ground_positions;
  affected_positions.reserve(groups.size());
  for (const auto &[pos, group] : groups) {
    affected_positions.push_back(pos);
    if (group.delete_ground) {
      if (const Domain::Tile *t = map->getTile(pos); t && t->hasGround()) {
        deleted_ground_positions.push_back(pos);
      }
    }
  }

  auto &history = getHistoryManager();
  history.beginOperation("Delete selection",
                         Domain::History::ActionType::Delete,
                         selection_service_.get());
  selection_service_->clear();

  const bool auto_border =
      brush_system_ && brush_system_->getSettingsService().getAutoBorder();
  DeleteBorderizeFlags border_flags;
  if (auto_border) {
    const Domain::IClientDataProvider *client =
        client_data_ ? static_cast<const Domain::IClientDataProvider *>(
                           client_data_)
                     : brush_system_->getRegistry().getClientDataService();
    border_flags = inspectDeletedBorderizableContent(
        *map, groups, brush_system_->getRegistry(), client);
  }

  for (const auto &pos : affected_positions) {
    if (border_flags.any_borderizable) {
      history.recordTileAndNeighborsBefore(map, pos);
    } else {
      history.recordTileBefore(pos, map->getTile(pos));
    }
  }
  if (!deleted_ground_positions.empty()) {
    history.recordZonePositionsBefore(map, deleted_ground_positions);
  }

  applyTileDeleteGroups(*map, groups);

  if (!deleted_ground_positions.empty()) {
    if (auto *zone_store = map->getZoneStore()) {
      zone_store->clearPositions(deleted_ground_positions);
    }
  }

  if (border_flags.any_borderizable && brush_system_) {
    std::vector<Domain::Position> rebuilt_tiles;
    Services::Selection::SelectionActions::borderizeTiles(
        *map, *brush_system_, affected_positions, &rebuilt_tiles,
        {.expand_neighbors = true,
         .align_structures = true,
         .borderize_ground = border_flags.has_ground},
        &history);
    affected_positions.insert(affected_positions.end(), rebuilt_tiles.begin(),
                              rebuilt_tiles.end());
  }

  history.endOperation(map, selection_service_.get());
  affected_positions =
      Utils::dedupeAndSortPositions(std::move(affected_positions));
  notifyTilesMutated(affected_positions);
}

size_t EditorSession::borderizeSelection() {
  return Services::Selection::SelectionActions::borderizeSelection(
      *this, brush_system_);
}

size_t EditorSession::randomizeSelection() {
  return Services::Selection::SelectionActions::randomizeSelection(
      *this, brush_system_);
}

size_t EditorSession::rotateSelection(bool clockwise) {
  return Services::Selection::SelectionActions::rotateSelection(*this,
                                                                clockwise);
}

std::string EditorSession::undo() {
  const auto *store =
      client_data_ ? &client_data_->getItemDefinitionStore() : nullptr;
  const uint64_t rev_before = document_->getHistoryManager().currentRevisionId();
  std::vector<Domain::Position> affected;
  std::string desc = document_->undo(store, selection_service_.get(), &affected);
  if (document_->getHistoryManager().currentRevisionId() != rev_before) {
    ++map_mutation_epoch_;
    if (!affected.empty()) {
      reconcileSearchResults(affected);
      updateUniquenessIndexForTiles(affected);
    }
  }
  return desc;
}

std::string EditorSession::redo() {
  const auto *store =
      client_data_ ? &client_data_->getItemDefinitionStore() : nullptr;
  const uint64_t rev_before = document_->getHistoryManager().currentRevisionId();
  std::vector<Domain::Position> affected;
  std::string desc = document_->redo(store, selection_service_.get(), &affected);
  if (document_->getHistoryManager().currentRevisionId() != rev_before) {
    ++map_mutation_epoch_;
    if (!affected.empty()) {
      reconcileSearchResults(affected);
      updateUniquenessIndexForTiles(affected);
    }
  }
  return desc;
}

void EditorSession::startPaste(
    const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
    bool replace_mode, const Domain::IZoneClipboardPayload *zone_payload) {
  paste_preview_.clear();
  paste_preview_.reserve(tiles.size());

  for (const auto &ct : tiles) {
    if (ct.tile) {
      paste_preview_.emplace_back(ct.relative_pos, ct.tile->clone());
    }
  }

  paste_zone_payload_ = zone_payload ? zone_payload->clone() : nullptr;
  is_pasting_ = !paste_preview_.empty();
  paste_replace_mode_ = replace_mode;

  if (is_pasting_) {
    auto provider = std::make_unique<Services::Preview::PastePreviewProvider>(
        paste_preview_);
    preview_service_.setProvider(std::move(provider));
  }
}

void EditorSession::cancelPaste() {
  is_pasting_ = false;
  paste_replace_mode_ = false;
  paste_preview_.clear();
  paste_zone_payload_.reset();
  preview_service_.clearPreview();
}

void EditorSession::confirmPaste(const Domain::Position &target_pos,
                                 bool replace_mode) {
  if (!is_pasting_ || paste_preview_.empty() || !document_) {
    return;
  }

  auto *map = document_->getMap();
  if (!map) {
    return;
  }

  std::vector<Domain::Position> affected_tiles;
  Services::ClipboardService::PasteOptions opts{};
  opts.replace_mode = replace_mode || paste_replace_mode_;
  opts.merge_paste =
      !opts.replace_mode && selection_settings_ && selection_settings_->merge_paste;
  opts.select_pasted = true;
  opts.brush_registry = brush_system_ ? &brush_system_->getRegistry() : nullptr;
  const bool auto_border_enabled =
      brush_system_ != nullptr &&
      brush_system_->getSettingsService().getAutoBorder();
  opts.borderize_paste = selection_settings_ &&
                         selection_settings_->borderize_paste &&
                         auto_border_enabled;
  if (opts.borderize_paste) {
    const bool any_copied_tile_has_ground = std::ranges::any_of(
        paste_preview_, [client = client_data_](const auto &ct) {
          if (!ct.tile) {
            return false;
          }
          if (ct.tile->hasGround()) {
            return true;
          }
          for (const auto &item : ct.tile->getItems()) {
            if (isGroundTypedItem(item.get(), client)) {
              return true;
            }
          }
          return false;
        });
    const bool borderize_ground =
        opts.replace_mode || any_copied_tile_has_ground;
    opts.on_borderize_tiles =
        Services::Selection::SelectionActions::makeBorderizeCallback(
            *map, *brush_system_, &document_->getHistoryManager(),
            &affected_tiles, borderize_ground);
  }
  opts.out_affected_tiles = &affected_tiles;
  opts.zone_payload = paste_zone_payload_.get();

  const size_t pasted_count = Services::ClipboardService::commitTiles(
      paste_preview_, map, selection_service_.get(),
      &document_->getHistoryManager(), target_pos, opts);

  if (pasted_count > 0) {
    if (!affected_tiles.empty()) {
      notifyTilesMutated(affected_tiles);
    } else {
      document_->setModified(true);
    }
  }

  cancelPaste();
}

} // namespace MapEditor::AppLogic
