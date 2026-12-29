#include "SelectionActions.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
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

namespace MapEditor::Services::Selection {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Domain::Selection::SelectionEntry;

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

const ::MapEditor::Brushes::GroundBrush *
findNeighborGroundBrush(const Domain::ChunkedMap &map,
                        const ::MapEditor::Brushes::BrushRegistry &registry,
                        const Domain::Position &pos) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      if (const Domain::Tile *neighbor =
              map.getTile(pos.x + dx, pos.y + dy, pos.z)) {
        if (const auto *gb =
                ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(registry, *neighbor)) {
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

struct StructureRebuildContext {
  Domain::ChunkedMap &map;
  ::MapEditor::Brushes::BrushRegistry &registry;
  const ::MapEditor::Brushes::DrawContext &border_ctx;
  bool carpet_stack_mode = false;
  const std::vector<const ::MapEditor::Brushes::CarpetBrush *> &seed_carpets;
  std::vector<const ::MapEditor::Brushes::WallBrush *> wall_brushes;
  std::vector<const ::MapEditor::Brushes::CarpetBrush *> carpet_brushes;
  std::vector<const ::MapEditor::Brushes::TableBrush *> table_brushes;
};

struct ExpandedBorderizeTargets {
  std::vector<Domain::Position> targets;
  std::vector<Domain::Position> base_targets;
  std::vector<Domain::Position> carpet_targets;
  std::vector<Domain::Position> border_targets;
  std::vector<const ::MapEditor::Brushes::CarpetBrush *> seed_carpets;
  std::vector<const ::MapEditor::Brushes::BorderBrush *> seed_borders;
  bool has_straight_run_expansion = false;
};

ExpandedBorderizeTargets expandAlignedBorderizeTargets(
    const Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    std::vector<Domain::Position> initial_targets, bool align_structures,
    bool carpet_stack_mode) {
  ExpandedBorderizeTargets out;
  out.targets = std::move(initial_targets);
  if (!align_structures) {
    return out;
  }

  for (const auto &pos : out.targets) {
    if (const Domain::Tile *tile = map.getTile(pos)) {
      if (!carpet_stack_mode) {
        ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::CarpetBrush>(
            *tile, registry, ::MapEditor::Brushes::BrushType::Carpet, nullptr,
            out.seed_carpets);
      }
      ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::BorderBrush>(
          *tile, registry, ::MapEditor::Brushes::BrushType::Border, nullptr,
          out.seed_borders);
    }
  }
  if (out.seed_carpets.empty() && out.seed_borders.empty()) {
    return out;
  }

  out.base_targets = out.targets;
  if (!out.seed_carpets.empty()) {
    out.carpet_targets = out.base_targets;
    ::MapEditor::Brushes::expandCarpetStraightRunsForTiles(
        map, &registry, out.base_targets, nullptr, true, out.carpet_targets);
    out.targets.insert(out.targets.end(), out.carpet_targets.begin(),
                       out.carpet_targets.end());
  }
  if (!out.seed_borders.empty()) {
    out.border_targets = out.base_targets;
    ::MapEditor::Brushes::expandBorderStraightRunsForTiles(
        map, &registry, out.base_targets, nullptr, true, out.border_targets);
    out.targets.insert(out.targets.end(), out.border_targets.begin(),
                       out.border_targets.end());
  }
  out.targets = Utils::dedupeAndSortPositions(std::move(out.targets));
  out.has_straight_run_expansion = (out.targets.size() > out.base_targets.size());
  return out;
}

void rebuildTileStructures(StructureRebuildContext &ctx,
                           const Domain::Position &pos, bool is_base_target,
                           bool is_carpet_target) {
  const Domain::Tile *tile = ctx.map.getTile(pos);
  if (!tile) {
    return;
  }
  if (!is_base_target) {
    if (!ctx.carpet_stack_mode && is_carpet_target) {
      for (const auto *cb : ctx.seed_carpets) {
        cb->rebuildTile(ctx.map, pos, nullptr, &ctx.border_ctx);
      }
    }
    return;
  }

  ctx.wall_brushes.clear();
  ctx.carpet_brushes.clear();
  ctx.table_brushes.clear();
  ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::WallBrush>(
      *tile, ctx.registry, ::MapEditor::Brushes::BrushType::Wall, nullptr, ctx.wall_brushes);
  if (!ctx.carpet_stack_mode) {
    ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::CarpetBrush>(
        *tile, ctx.registry, ::MapEditor::Brushes::BrushType::Carpet, nullptr,
        ctx.carpet_brushes);
  }
  ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::TableBrush>(
      *tile, ctx.registry, ::MapEditor::Brushes::BrushType::Table, nullptr,
      ctx.table_brushes);

  for (const auto *wb : ctx.wall_brushes) {
    wb->rebuildTile(ctx.map, pos);
  }
  for (const auto *cb : ctx.carpet_brushes) {
    cb->rebuildTile(ctx.map, pos, nullptr, &ctx.border_ctx);
  }
  for (const auto *tb : ctx.table_brushes) {
    tb->rebuildTile(ctx.map, pos, nullptr, &ctx.border_ctx);
  }
}

void rebuildBorderBrushesSimultaneous(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    const ExpandedBorderizeTargets &plan,
    const ::MapEditor::Brushes::DrawContext &border_ctx) {
  if (plan.seed_borders.empty() || plan.border_targets.empty()) {
    return;
  }

  std::unordered_map<const ::MapEditor::Brushes::BorderBrush *,
                     std::vector<Domain::Position>>
      positions_by_border;
  std::vector<const ::MapEditor::Brushes::BorderBrush *> tile_borders;
  for (const auto &pos : plan.border_targets) {
    const Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    const bool is_base_target =
        !plan.has_straight_run_expansion ||
        std::binary_search(plan.base_targets.begin(), plan.base_targets.end(),
                           pos);
    tile_borders.clear();
    ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<::MapEditor::Brushes::BorderBrush>(
        *tile, registry, ::MapEditor::Brushes::BrushType::Border, nullptr, tile_borders);
    for (const auto *bb : tile_borders) {
      if (is_base_target ||
          std::find(plan.seed_borders.begin(), plan.seed_borders.end(), bb) !=
              plan.seed_borders.end()) {
        positions_by_border[bb].push_back(pos);
      }
    }
  }

  for (const auto *bb : plan.seed_borders) {
    if (const auto it = positions_by_border.find(bb);
        it != positions_by_border.end() && !it->second.empty()) {
      bb->rebuildTilesSimultaneous(map, it->second, nullptr, &border_ctx);
    }
  }
}

const ::MapEditor::Brushes::GroundBrush *
resolveGroundBorderizeBrush(const Domain::ChunkedMap &map,
                            const ::MapEditor::Brushes::BrushRegistry &registry,
                            const Domain::Position &pos,
                            const Domain::Tile *tile) {
  const ::MapEditor::Brushes::GroundBrush *ground_brush =
      tile ? ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(registry,
                                                                   *tile)
           : nullptr;
  if (!ground_brush &&
      (!tile || !::MapEditor::Brushes::GroundBrush::hasEffectiveGround(registry,
                                                                       *tile))) {
    ground_brush = findNeighborGroundBrush(map, registry, pos);
  }
  return ground_brush;
}

bool finalizeBorderizedTile(
    Domain::ChunkedMap &map, const Domain::Position &pos,
    const Domain::Tile *before_tile, Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_mutated_tiles) {
  const Domain::Tile *after_tile = map.getTile(pos);
  if (sameTileState(before_tile, after_tile)) {
    return false;
  }
  if (after_tile && Domain::canPruneEmptyTile(map, *after_tile)) {
    map.removeTile(pos);
    after_tile = map.getTile(pos);
  }
  if (sameTileState(before_tile, after_tile)) {
    return false;
  }
  if (history && Utils::isWithinMapBounds(map, pos)) {
    history->recordTileBefore(pos, before_tile);
  }
  if (out_mutated_tiles) {
    out_mutated_tiles->push_back(pos);
  }
  return true;
}

size_t borderizeTilesImpl(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    const Services::BrushSettingsService *brush_settings,
    const Services::ClientDataService *client_data,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, BorderizeOptions options,
    const Services::Autoborder::AutoborderExperimentalConfig
        *experimental_config,
    Domain::History::HistoryManager *history) {
  if (positions.empty() ||
      (!options.borderize_ground && !options.align_structures)) {
    return 0;
  }

  auto initial_targets =
      collectBorderizeTargets(map, positions, options.expand_neighbors);
  if (initial_targets.empty()) {
    return 0;
  }

  const Services::Autoborder::AutoborderExperimentalConfig *effective_exp_cfg =
      experimental_config
          ? experimental_config
          : (brush_settings ? &brush_settings->getExperimentalAutoborder()
                            : nullptr);

  ::MapEditor::Brushes::DrawContext border_ctx;
  border_ctx.brushSettings = brush_settings;
  border_ctx.clientData =
      client_data ? client_data : registry.getClientDataService();
  border_ctx.brushRegistry = &registry;
  border_ctx.experimentalConfig = effective_exp_cfg;

  const bool carpet_stack_mode =
      brush_settings && brush_settings->getCarpetStackMode();
  const auto plan = expandAlignedBorderizeTargets(
      map, registry, std::move(initial_targets), options.align_structures,
      carpet_stack_mode);

  if (!options.align_structures) {
    size_t mutated_count = 0;
    for (const auto &pos : plan.targets) {
      const Domain::Tile *before_tile = map.getTile(pos);
      const auto *ground_brush =
          resolveGroundBorderizeBrush(map, registry, pos, before_tile);
      if (!ground_brush) {
        continue;
      }
      std::unique_ptr<Domain::Tile> before_clone =
          before_tile ? before_tile->clone() : nullptr;
      ground_brush->rebuildTile(map, pos, nullptr, &border_ctx);
      if (finalizeBorderizedTile(map, pos, before_clone.get(), history,
                                 out_mutated_tiles)) {
        ++mutated_count;
      }
    }
    return mutated_count;
  }

  std::vector<std::unique_ptr<Domain::Tile>> before_clones;
  before_clones.reserve(plan.targets.size());
  for (const auto &pos : plan.targets) {
    const Domain::Tile *before_tile = map.getTile(pos);
    before_clones.push_back(before_tile ? before_tile->clone() : nullptr);
  }

  StructureRebuildContext rebuild_ctx{
      .map = map,
      .registry = registry,
      .border_ctx = border_ctx,
      .carpet_stack_mode = carpet_stack_mode,
      .seed_carpets = plan.seed_carpets,
  };

  for (const auto &pos : plan.targets) {
    const bool is_base_target =
        !plan.has_straight_run_expansion ||
        std::binary_search(plan.base_targets.begin(), plan.base_targets.end(),
                           pos);

    if (options.borderize_ground && is_base_target) {
      const Domain::Tile *tile = map.getTile(pos);
      if (const auto *ground_brush =
              resolveGroundBorderizeBrush(map, registry, pos, tile)) {
        ground_brush->rebuildTile(map, pos, nullptr, &border_ctx);
      }
    }

    const bool is_carpet_target =
        is_base_target ||
        (!plan.carpet_targets.empty() &&
         std::binary_search(plan.carpet_targets.begin(),
                            plan.carpet_targets.end(), pos));
    rebuildTileStructures(rebuild_ctx, pos, is_base_target, is_carpet_target);
  }

  rebuildBorderBrushesSimultaneous(map, registry, plan, border_ctx);

  size_t mutated_count = 0;
  for (size_t i = 0; i < plan.targets.size(); ++i) {
    if (finalizeBorderizedTile(map, plan.targets[i], before_clones[i].get(),
                               history, out_mutated_tiles)) {
      ++mutated_count;
    }
  }

  return mutated_count;
}

} // namespace

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushSystem &brush_system,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, BorderizeOptions options,
    Domain::History::HistoryManager *history) {
  const auto &settings = brush_system.getSettingsService();
  return borderizeTilesImpl(
      map, brush_system.getRegistry(), &settings, nullptr, positions,
      out_mutated_tiles, options, &settings.getExperimentalAutoborder(),
      history);
}

size_t SelectionActions::borderizeTiles(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    std::vector<Domain::Position> *out_mutated_tiles, BorderizeOptions options,
    const Services::Autoborder::AutoborderExperimentalConfig
        *experimental_config,
    Domain::History::HistoryManager *history,
    const BrushSettingsService *brush_settings,
    const ClientDataService *client_data) {
  return borderizeTilesImpl(map, registry, brush_settings, client_data,
                            positions, out_mutated_tiles, options,
                            experimental_config, history);
}

size_t SelectionActions::randomizeGroundTiles(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    const ClientDataService *client_data,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_mutated_tiles) {
  if (positions.empty()) {
    return 0;
  }

  const ClientDataService *resolved_client_data =
      client_data ? client_data : registry.getClientDataService();

  size_t mutated_count = 0;
  std::vector<uint32_t> weights;
  std::vector<uint16_t> ids;

  for (const auto &pos : positions) {
    Domain::Tile *tile = map.getTile(pos);
    Domain::Item *ground = tile ? tile->getGround() : nullptr;
    if (!tile || !ground) {
      continue;
    }
    // Preserve ground-equivalent border variants (e.g. Banuta floor edges in
    // 7.60-8.00) stored directly in tile->ground_ — matching RME PR #1188.
    if (::MapEditor::Brushes::GroundBrush::resolveBorderBaseGroundId(
            registry, ground) != 0) {
      continue;
    }
    const auto *gb =
        ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
    if (!gb || !gb->isReRandomizable()) {
      continue;
    }

    weights.clear();
    ids.clear();
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ids.push_back(id);
        weights.push_back(chance);
      }
    }
    if (ids.size() <= 1) {
      continue;
    }

    const auto picked =
        ::MapEditor::Brushes::WeightedSelection::select(registry.getRng(), weights);
    uint16_t new_id = picked ? ids[*picked] : ids.front();
    if (const auto *md = registry.getBorderItemMetadata(new_id);
        md && md->groundEquivalent != 0) {
      new_id = md->groundEquivalent;
    }

    if (new_id == 0 || new_id == ground->getServerId()) {
      continue;
    }

    const Domain::ItemType *type =
        resolved_client_data
            ? resolved_client_data->getItemTypeByServerId(new_id)
            : nullptr;
    if (resolved_client_data && !type) {
      continue;
    }
    if (!resolved_client_data &&
        (ground->getType() != nullptr || ground->getClientId() != 0)) {
      continue;
    }

    if (history) {
      history->recordTileBefore(pos, tile);
    }
    ground->setServerId(new_id);
    if (type) {
      ground->setType(type);
      ground->setClientId(type->client_id);
    }
    tile->markDirty();

    ++mutated_count;
    if (out_mutated_tiles) {
      out_mutated_tiles->push_back(pos);
    }
  }

  return mutated_count;
}

std::function<void(const std::vector<Domain::Position> &)>
SelectionActions::makeBorderizeCallback(
    Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushSystem &brush_system,
    Domain::History::HistoryManager *history,
    std::vector<Domain::Position> *out_affected_tiles, bool borderize_ground) {
  return [&map, &brush_system, history, out_affected_tiles,
          borderize_ground](const std::vector<Domain::Position> &tiles) {
    std::vector<Domain::Position> rebuilt;
    borderizeTiles(map, brush_system, tiles, &rebuilt,
                   {.expand_neighbors = true,
                    .align_structures = true,
                    .borderize_ground = borderize_ground},
                   history);
    if (out_affected_tiles && !rebuilt.empty()) {
      out_affected_tiles->insert(out_affected_tiles->end(), rebuilt.begin(),
                                 rebuilt.end());
    }
  };
}

bool SelectionActions::selectionHasGround(
    const Domain::ChunkedMap &map, const SelectionService &selection,
    const ClientDataService *client_data) {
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

size_t SelectionActions::borderizeSelection(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    ::MapEditor::Brushes::BrushSystem *brush_system) {
  auto *map = document.getMap();
  auto &selection = history_view.getSelectionService();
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
  std::unordered_map<Domain::Position, TrackedTileItems> tracked_items;
  std::vector<SelectionEntry> non_item_entries;
  non_item_entries.reserve(entries.size());
  for (const auto &entry : entries) {
    if (entry.getType() != EntityType::Item) {
      non_item_entries.push_back(entry);
      continue;
    }
    if (const Domain::Tile *tile = map->getTile(entry.getPosition())) {
      if (const Domain::Item *item = tile->getItem(entry.getStackIndex())) {
        recordTrackedItem(tracked_items[entry.getPosition()], item, &registry);
      }
    }
  }

  auto &history = history_view.getHistoryManager();
  history.beginOperation("Borderize selection",
                         Domain::History::ActionType::Other, &selection);

  std::vector<Domain::Position> mutated;
  const size_t changed = borderizeTiles(
      *map, *brush_system, selected_positions, &mutated,
      {.expand_neighbors = false,
       .align_structures = false,
       .borderize_ground = true},
      &history);
  if (changed == 0) {
    history.cancelOperation();
    return 0;
  }

  if (!tracked_items.empty()) {
    std::vector<Domain::Position> whole_tile_positions;
    for (const auto &pos : selected_positions) {
      if (selection.isWholeTileSelected(pos)) {
        whole_tile_positions.push_back(pos);
      }
    }
    SelectionService::BatchScope batch(selection);
    selection.clear();
    for (const auto &entry : non_item_entries) {
      selection.addEntity(entry);
    }
    for (auto &[pos, tracked] : tracked_items) {
      if (const Domain::Tile *tile = map->getTile(pos)) {
        reselectTrackedTileItems(pos, *tile, tracked, selection, &registry);
      }
    }
    for (const auto &pos : whole_tile_positions) {
      selection.markWholeTile(pos);
    }
  }

  history.endOperation(map, &selection);
  document.notifyTilesMutated(mutated);
  return changed;
}

size_t SelectionActions::randomizeSelection(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    ::MapEditor::Brushes::BrushSystem *brush_system) {
  auto *map = document.getMap();
  auto &selection = history_view.getSelectionService();
  if (!map || !brush_system || selection.isEmpty()) {
    return 0;
  }

  const auto selected_positions = selection.getPositions();
  std::vector<Domain::Position> candidate_positions;
  candidate_positions.reserve(selected_positions.size());
  for (const auto &pos : selected_positions) {
    if (selection.isGroundSelected(pos)) {
      candidate_positions.push_back(pos);
    }
  }
  if (candidate_positions.empty()) {
    return 0;
  }

  auto &history = history_view.getHistoryManager();
  history.beginOperation("Randomize selection",
                         Domain::History::ActionType::Other, &selection);

  std::vector<Domain::Position> mutated;
  mutated.reserve(candidate_positions.size());
  const size_t changed = randomizeGroundTiles(
      *map, brush_system->getRegistry(), candidate_positions,
      document.getClientData(), &history, &mutated);
  if (changed == 0) {
    history.cancelOperation();
    return 0;
  }

  {
    SelectionService::BatchScope batch(selection);
    for (const auto &pos : mutated) {
      if (const Domain::Tile *tile = map->getTile(pos);
          tile && tile->hasGround() && selection.isGroundSelected(pos)) {
        selection.removeEntity(EntityId{pos, EntityType::Ground, 0});
        selection.addEntity(
            SelectionEntry::forGround(pos, tile->getGround()->getServerId()));
      }
    }
  }

  history.endOperation(map, &selection);
  document.notifyTilesMutated(mutated);
  return changed;
}

} // namespace MapEditor::Services::Selection
