#include "SelectionActions.h"
#include "Application/EditorSession.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/PostBorderizeSelectionTracker.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

namespace {

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs) {
  if (lhs == rhs) {
    return true;
  }
  if (!lhs || !rhs) {
    return false;
  }
  return lhs->hasSameState(rhs);
}

const Brushes::GroundBrush *
findNeighborGroundBrush(const Domain::ChunkedMap &map,
                        const Brushes::BrushRegistry &registry,
                        const Domain::Position &pos) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      if (const Domain::Tile *neighbor =
              map.getTile(pos.x + dx, pos.y + dy, pos.z)) {
        if (const auto *gb =
                Brushes::GroundBrush::resolveGroundBrush(registry, *neighbor)) {
          return gb;
        }
      }
    }
  }
  return nullptr;
}

std::vector<Domain::Position>
collectBorderizeTargets(const Domain::ChunkedMap &map,
                        std::span<const Domain::Position> positions,
                        bool expand_neighbors) {
  if (expand_neighbors) {
    return Utils::expandNeighborhoodInBounds(map, positions);
  }
  std::vector<Domain::Position> targets;
  targets.reserve(positions.size());
  for (const auto &pos : positions) {
    if (Utils::isWithinMapBounds(map, pos)) {
      targets.push_back(pos);
    }
  }
  return Utils::dedupeAndSortPositions(std::move(targets));
}

void rebuildTileStructures(
    Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
    const Domain::Position &pos, bool is_base_target, bool carpet_stack_mode,
    const std::vector<const Brushes::CarpetBrush *> &seed_carpets,
    const Brushes::DrawContext &border_ctx,
    std::vector<const Brushes::WallBrush *> &wall_brushes,
    std::vector<const Brushes::CarpetBrush *> &carpet_brushes,
    std::vector<const Brushes::TableBrush *> &table_brushes) {
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) {
    return;
  }
  if (!is_base_target) {
    if (!carpet_stack_mode) {
      for (const auto *cb : seed_carpets) {
        cb->rebuildTile(map, pos, nullptr, &border_ctx);
      }
    }
    return;
  }

  wall_brushes.clear();
  carpet_brushes.clear();
  table_brushes.clear();
  Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::WallBrush>(
      *tile, registry, Brushes::BrushType::Wall, nullptr, wall_brushes);
  if (!carpet_stack_mode) {
    Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::CarpetBrush>(
        *tile, registry, Brushes::BrushType::Carpet, nullptr, carpet_brushes);
  }
  Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::TableBrush>(
      *tile, registry, Brushes::BrushType::Table, nullptr, table_brushes);

  for (const auto *wb : wall_brushes) {
    wb->rebuildTile(map, pos);
  }
  for (const auto *cb : carpet_brushes) {
    cb->rebuildTile(map, pos, nullptr, &border_ctx);
  }
  for (const auto *tb : table_brushes) {
    tb->rebuildTile(map, pos, nullptr, &border_ctx);
  }
}

size_t borderizeTilesImpl(
    Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
    const Services::BrushSettingsService *brush_settings,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, bool expand_neighbors,
    bool align_structures,
    const Services::Autoborder::AutoborderExperimentalConfig
        *experimental_config,
    bool borderize_ground, Domain::History::HistoryManager *history) {
  if (positions.empty() || (!borderize_ground && !align_structures)) {
    return 0;
  }

  auto targets = collectBorderizeTargets(map, positions, expand_neighbors);
  if (targets.empty()) {
    return 0;
  }

  Brushes::DrawContext border_ctx;
  border_ctx.brushSettings = brush_settings;
  border_ctx.clientData = registry.getClientDataService();
  border_ctx.brushRegistry = &registry;
  border_ctx.experimentalConfig = experimental_config;

  const bool carpet_stack_mode =
      brush_settings && brush_settings->getCarpetStackMode();

  std::vector<Domain::Position> base_targets;
  std::vector<const Brushes::CarpetBrush *> seed_carpets;
  bool has_straight_run_expansion = false;
  if (align_structures && !carpet_stack_mode) {
    for (const auto &pos : targets) {
      if (const Domain::Tile *tile = map.getTile(pos)) {
        Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::CarpetBrush>(
            *tile, registry, Brushes::BrushType::Carpet, nullptr, seed_carpets);
      }
    }
    if (!seed_carpets.empty()) {
      base_targets = targets;
      Brushes::expandCarpetStraightRunsForTiles(map, &registry, base_targets,
                                                nullptr, true, targets);
      has_straight_run_expansion = (targets.size() > base_targets.size());
    }
  }

  if (history) {
    for (const auto &pos : targets) {
      if (Utils::isWithinMapBounds(map, pos)) {
        history->recordTileBefore(pos, map.getTile(pos));
      }
    }
  }

  std::vector<const Brushes::WallBrush *> wall_brushes;
  std::vector<const Brushes::CarpetBrush *> carpet_brushes;
  std::vector<const Brushes::TableBrush *> table_brushes;
  size_t mutated_count = 0;

  for (const auto &pos : targets) {
    const bool is_base_target =
        !has_straight_run_expansion ||
        std::binary_search(base_targets.begin(), base_targets.end(), pos);
    const Domain::Tile *before_tile = map.getTile(pos);
    std::unique_ptr<Domain::Tile> before_clone =
        before_tile ? before_tile->clone() : nullptr;

    if (borderize_ground && is_base_target) {
      const Brushes::GroundBrush *ground_brush =
          before_tile
              ? Brushes::GroundBrush::resolveGroundBrush(registry, *before_tile)
              : nullptr;
      if (!ground_brush && (!before_tile || !before_tile->hasGround())) {
        ground_brush = findNeighborGroundBrush(map, registry, pos);
      }
      if (ground_brush) {
        ground_brush->rebuildTile(
            map, pos, nullptr, experimental_config ? &border_ctx : nullptr);
      }
    }

    if (align_structures) {
      rebuildTileStructures(map, registry, pos, is_base_target,
                            carpet_stack_mode, seed_carpets, border_ctx,
                            wall_brushes, carpet_brushes, table_brushes);
    }

    const Domain::Tile *after_tile = map.getTile(pos);
    if (!sameTileState(before_clone.get(), after_tile)) {
      ++mutated_count;
      if (out_mutated_tiles) {
        out_mutated_tiles->push_back(pos);
      }
    }
  }

  return mutated_count;
}

} // namespace

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, bool expand_neighbors,
    bool align_structures, bool borderize_ground,
    Domain::History::HistoryManager *history) {
  const auto &settings = brush_system.getSettingsService();
  return borderizeTilesImpl(
      map, brush_system.getRegistry(), &settings, positions, out_mutated_tiles,
      expand_neighbors, align_structures, &settings.getExperimentalAutoborder(),
      borderize_ground, history);
}

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, bool expand_neighbors,
    bool align_structures,
    const Services::Autoborder::AutoborderExperimentalConfig
        *experimental_config,
    bool borderize_ground, Domain::History::HistoryManager *history) {
  return borderizeTilesImpl(map, registry, nullptr, positions,
                            out_mutated_tiles, expand_neighbors,
                            align_structures, experimental_config,
                            borderize_ground, history);
}

std::function<void(const std::vector<Domain::Position> &)>
SelectionActions::makeBorderizeCallback(
    Domain::ChunkedMap &map, Brushes::BrushSystem &brush_system,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_affected_tiles, bool borderize_ground) {
  return [&map, &brush_system, history, out_affected_tiles,
          borderize_ground](const std::vector<Domain::Position> &tiles) {
    std::vector<Domain::Position> rebuilt;
    borderizeTiles(map, brush_system, tiles, &rebuilt,
                   /*expand_neighbors=*/true, /*align_structures=*/true,
                   borderize_ground, history);
    if (out_affected_tiles && !rebuilt.empty()) {
      out_affected_tiles->insert(out_affected_tiles->end(), rebuilt.begin(),
                                 rebuilt.end());
    }
  };
}

bool SelectionActions::selectionHasGround(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService &selection,
    const Services::ClientDataService *client_data) {
  for (const auto &entry : selection.getAllEntries()) {
    if (entry.getType() == EntityType::Ground) {
      return true;
    }
    if (entry.getType() == EntityType::Item) {
      const Domain::Tile *tile = map.getTile(entry.getPosition());
      const Domain::Item *item =
          tile ? tile->getItem(entry.getStackIndex()) : nullptr;
      if (!item) {
        continue;
      }
      const Domain::ItemType *type = item->getType();
      if (!type && client_data) {
        type = client_data->getItemTypeByServerId(item->getServerId());
      }
      if (type && type->isGround()) {
        return true;
      }
    }
  }
  return false;
}

size_t SelectionActions::borderizeSelection(EditorSession &session,
                                            Brushes::BrushSystem *brush_system) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || !brush_system || selection.isEmpty()) {
    return 0;
  }

  const auto selected_positions = selection.getPositions();
  if (selected_positions.empty()) {
    return 0;
  }

  // Snapshot non-border items by pointer/identity and border items by
  // (server_id, count) so delete+reallocate in GroundBrush::updateBorderItems
  // cannot ABA-match borders.
  const auto &registry = brush_system->getRegistry();
  const auto entries = selection.getAllEntries();
  std::unordered_map<Domain::Position, Services::Selection::TrackedTileItems>
      tracked_items;
  std::vector<SelectionEntry> non_item_entries;
  non_item_entries.reserve(entries.size());
  for (const auto &entry : entries) {
    if (entry.getType() != EntityType::Item) {
      non_item_entries.push_back(entry);
      continue;
    }
    if (const Domain::Tile *tile = map->getTile(entry.getPosition())) {
      if (const Domain::Item *item = tile->getItem(entry.getStackIndex())) {
        Services::Selection::recordTrackedItem(
            tracked_items[entry.getPosition()], item, &registry);
      }
    }
  }

  auto &history = session.getHistoryManager();
  history.beginOperation("Borderize selection",
                         Domain::History::ActionType::Other, &selection);

  std::vector<Domain::Position> mutated;
  const size_t changed = borderizeTiles(
      *map, *brush_system, selected_positions, &mutated,
      /*expand_neighbors=*/false, /*align_structures=*/false,
      /*borderize_ground=*/true, &history);
  if (changed == 0) {
    history.cancelOperation();
    return 0;
  }

  if (!tracked_items.empty()) {
    Services::Selection::SelectionService::BatchScope batch(selection);
    selection.clear();
    for (const auto &entry : non_item_entries) {
      selection.addEntity(entry);
    }
    for (auto &[pos, tracked] : tracked_items) {
      if (const Domain::Tile *tile = map->getTile(pos)) {
        Services::Selection::reselectTrackedTileItems(pos, *tile, tracked,
                                                      selection, &registry);
      }
    }
  }

  history.endOperation(map, &selection);
  session.notifyTilesMutated(mutated);
  return changed;
}

size_t SelectionActions::randomizeSelection(EditorSession &session,
                                            Brushes::BrushSystem *brush_system) {
  auto *map = session.getMap();
  auto &selection = session.getSelectionService();
  if (!map || !brush_system || selection.isEmpty()) {
    return 0;
  }

  auto &registry = brush_system->getRegistry();
  const auto *client_data = session.getClientData();
  const auto selected_positions = selection.getPositions();

  struct RandomizeTarget {
    Domain::Position pos;
    const Brushes::GroundBrush *brush = nullptr;
  };
  std::vector<RandomizeTarget> targets;
  targets.reserve(selected_positions.size());

  for (const auto &pos : selected_positions) {
    if (!selection.isGroundSelected(pos)) {
      continue;
    }
    const Domain::Tile *tile = map->getTile(pos);
    if (!tile || !tile->hasGround()) {
      continue;
    }
    const auto *gb = Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
    if (!gb || !gb->isReRandomizable()) {
      continue;
    }
    size_t drawable_count = 0;
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ++drawable_count;
      }
    }
    if (drawable_count > 1) {
      targets.push_back({pos, gb});
    }
  }

  if (targets.empty()) {
    return 0;
  }

  auto &history = session.getHistoryManager();
  history.beginOperation("Randomize selection",
                         Domain::History::ActionType::Other, &selection);
  for (const auto &target : targets) {
    history.recordTileBefore(target.pos, map->getTile(target.pos));
  }

  std::vector<Domain::Position> mutated;
  mutated.reserve(targets.size());
  std::vector<uint32_t> weights;
  std::vector<uint16_t> ids;

  Services::Selection::SelectionService::BatchScope batch(selection);
  for (const auto &target : targets) {
    Domain::Tile *tile = map->getTile(target.pos);
    Domain::Item *ground = tile ? tile->getGround() : nullptr;
    if (!tile || !ground) {
      continue;
    }

    weights.clear();
    ids.clear();
    for (const auto &[id, chance] : target.brush->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ids.push_back(id);
        weights.push_back(chance);
      }
    }
    if (ids.empty()) {
      continue;
    }

    const auto picked =
        Brushes::WeightedSelection::select(registry.getRng(), weights);
    uint16_t new_id = picked ? ids[*picked] : ids.front();
    if (const auto *md = registry.getBorderItemMetadata(new_id);
        md && md->groundEquivalent != 0) {
      new_id = md->groundEquivalent;
    }

    if (new_id == 0 || new_id == ground->getServerId()) {
      continue;
    }

    if (client_data) {
      const auto *type = client_data->getItemTypeByServerId(new_id);
      if (!type) {
        continue;
      }
      ground->setServerId(new_id);
      ground->setType(type);
      ground->setClientId(type->client_id);
    } else if (ground->getType() == nullptr && ground->getClientId() == 0) {
      ground->setServerId(new_id);
    } else {
      continue;
    }
    tile->markDirty();

    if (selection.isGroundSelected(target.pos)) {
      selection.removeEntity(EntityId{target.pos, EntityType::Ground, 0});
      selection.addEntity(SelectionEntry::forGround(target.pos, new_id));
    }
    mutated.push_back(target.pos);
  }

  if (mutated.empty()) {
    history.cancelOperation();
    return 0;
  }

  history.endOperation(map, &selection);
  session.notifyTilesMutated(mutated);
  return mutated.size();
}

} // namespace MapEditor::AppLogic
