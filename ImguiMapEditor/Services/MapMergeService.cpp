#include "Services/MapMergeService.h"

#include "Core/Config.h"
#include "Core/IMapDocumentView.h"
#include "Domain/Chunk.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapMergeEntities.h"
#include "Services/Map/MixedSpawnExtractor.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <spdlog/spdlog.h>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Services {
namespace {

using Clock = std::chrono::steady_clock;

void updateImportedBounds(MapMergeService::MergeResult &result,
                          const Domain::Position &pos) noexcept {
  if (!result.has_imported_bounds) {
    result.imported_min = pos;
    result.imported_max = pos;
    result.has_imported_bounds = true;
    return;
  }
  result.imported_min.x = std::min(result.imported_min.x, pos.x);
  result.imported_min.y = std::min(result.imported_min.y, pos.y);
  result.imported_min.z = std::min(result.imported_min.z, pos.z);
  result.imported_max.x = std::max(result.imported_max.x, pos.x);
  result.imported_max.y = std::max(result.imported_max.y, pos.y);
  result.imported_max.z = std::max(result.imported_max.z, pos.z);
}

struct MergeSessionState {
  Domain::ChunkedMap *target_map = nullptr;
  const Domain::ChunkedMap *source = nullptr;
  MapMergeService::MergeOptions options{};
  Domain::History::HistoryManager *active_history = nullptr;
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;

  int32_t max_x = Config::Map::MAX_SIZE - 1;
  int32_t max_y = Config::Map::MAX_SIZE - 1;
  Domain::FluidMapping src_fluid = Domain::FluidMapping::Tfs;
  Domain::FluidMapping dst_fluid = Domain::FluidMapping::Tfs;
  const Domain::IZoneStore *src_zone_store = nullptr;
  Domain::IZoneStore *dst_zone_store = nullptr;
  bool merge_zones = false;
  bool adopt_zone_store_on_finalize = false;
  bool disallow_duplicate_monster_per_tile = false;
  std::string adopt_zone_system_id;

  std::unordered_map<uint32_t, uint32_t> town_id_map;
  std::unordered_map<uint32_t, uint32_t> house_id_map;
  std::vector<uint32_t> inserted_house_ids;
  std::vector<Domain::Position> zone_source_positions;
  std::vector<Domain::Position> zone_clear_targets;
  std::vector<Domain::Position> zone_history_targets;
  std::vector<Domain::Position> merged_spawn_positions;
  std::unordered_set<Domain::Position> merged_creature_pos_set;
};

void prepareMergeEntitiesAndZones(MergeSessionState &st,
                                  const MapMergeService::BoundsAnalysis &bounds,
                                  MapMergeService::MergeResult &result) {
  if (st.options.expand_to_fit && bounds.can_expand_to_fit) {
    if (st.active_history) {
      st.active_history->recordMapSizeBefore(st.target_map);
    }
    st.target_map->setSize(bounds.required_width, bounds.required_height);
    result.expanded = true;
    result.expanded_width = bounds.required_width;
    result.expanded_height = bounds.required_height;
  }

  st.max_x = st.target_map->getWidth() > 0
                 ? static_cast<int32_t>(st.target_map->getWidth()) - 1
                 : Config::Map::MAX_SIZE - 1;
  st.max_y = st.target_map->getHeight() > 0
                 ? static_cast<int32_t>(st.target_map->getHeight()) - 1
                 : Config::Map::MAX_SIZE - 1;

  MapMergeEntities::mergeTowns(*st.target_map, *st.source, st.options.offset,
                               st.options.town_mode, st.max_x, st.max_y,
                               st.active_history, st.town_id_map,
                               result.towns_merged);
  st.inserted_house_ids.clear();
  MapMergeEntities::mergeHouses(
      *st.target_map, *st.source, st.options.offset, st.options.house_mode,
      st.max_x, st.max_y, st.active_history, st.town_id_map, st.house_id_map,
      result.houses_merged, result.house_exits_updated,
      &st.inserted_house_ids);
  MapMergeEntities::mergeWaypoints(
      *st.target_map, *st.source, st.options.offset,
      st.options.overwrite_existing, st.max_x, st.max_y, st.active_history,
      result.waypoints_merged);

  st.src_fluid = st.source->getFormatProfile().fluid_mapping;
  st.dst_fluid = st.target_map->getFormatProfile().fluid_mapping;
  st.disallow_duplicate_monster_per_tile =
      Domain::resolveFormatRules(st.target_map->getFormatProfile())
          .disallow_duplicate_monster_per_tile;

  st.adopt_zone_store_on_finalize = false;
  st.adopt_zone_system_id.clear();

  const std::string_view src_zone_sys =
      st.source->getFormatProfile().zone_system_id;
  st.src_zone_store = st.source->getZoneStore();
  st.dst_zone_store = st.target_map->getZoneStore();

  // Defer zone-system adoption onto a zoneless target map until
  // finalizeMergeExitsAndZones(), once we know at least one zoned source tile
  // actually fell within target bounds (RME parity for Canary v5 & TFS 0x0040).
  const std::string_view dst_zone_sys =
      st.target_map->getFormatProfile().zone_system_id;
  if (st.src_zone_store != nullptr && !st.src_zone_store->empty() &&
      !src_zone_sys.empty() && st.dst_zone_store == nullptr &&
      (dst_zone_sys.empty() || dst_zone_sys == src_zone_sys) &&
      st.src_zone_store->systemId() == src_zone_sys) {
    const Domain::EffectiveFormatRules target_rules =
        Domain::resolveFormatRules(st.target_map->getFormatProfile());
    std::optional<IO::ZoneCodecRegistry> default_codecs;
    const IO::ZoneCodecRegistry &codecs =
        IO::resolveZoneCodecRegistry(st.zone_codecs, default_codecs);
    const IO::IZoneCodec *codec = codecs.find(src_zone_sys);
    const bool permitted =
        (codec != nullptr && codec->isAllowedBy(target_rules)) ||
        (src_zone_sys == Domain::ZoneSystems::kCanary &&
         target_rules.allow_canary_tile_zone_19) ||
        (src_zone_sys == Domain::ZoneSystems::kTfs &&
         target_rules.allow_tfs_zone_flag_0x0040);
    if (permitted && codec != nullptr) {
      st.adopt_zone_store_on_finalize = true;
      st.adopt_zone_system_id = std::string(src_zone_sys);
    }
  }

  st.merge_zones =
      st.src_zone_store != nullptr && !src_zone_sys.empty() &&
      ((st.dst_zone_store != nullptr && src_zone_sys == dst_zone_sys &&
        st.src_zone_store->systemId() == st.dst_zone_store->systemId()) ||
       st.adopt_zone_store_on_finalize);
}

void mergeSingleSourceTile(MergeSessionState &st,
                           const Domain::Tile *source_tile,
                           MapMergeService::MergeResult &result) {
  if (!source_tile) {
    return;
  }

  const auto &source_pos = source_tile->getPosition();
  const int64_t tx = static_cast<int64_t>(source_pos.x) + st.options.offset.x;
  const int64_t ty = static_cast<int64_t>(source_pos.y) + st.options.offset.y;
  const int64_t tz = static_cast<int64_t>(source_pos.z) + st.options.offset.z;
  if (tx < 0 || ty < 0 || tx > st.max_x || ty > st.max_y ||
      tz < Domain::ChunkedMap::FLOOR_MIN ||
      tz > Domain::ChunkedMap::FLOOR_MAX) {
    ++result.tiles_skipped;
    return;
  }

  const Domain::Position target_pos{static_cast<int32_t>(tx),
                                    static_cast<int32_t>(ty),
                                    static_cast<int16_t>(tz)};

  Domain::Tile *existing_tile = st.target_map->getTile(target_pos);
  if (st.active_history) {
    st.active_history->recordTileBefore(target_pos, existing_tile);
  }

  const int creatures_before = result.creatures_merged;
  if (st.options.overwrite_existing || !existing_tile) {
    if (st.options.overwrite_existing && existing_tile) {
      MapMergeEntities::detachOverwrittenTargetHouse(
          *st.target_map, existing_tile, target_pos, st.active_history);
    }
    auto new_tile = source_tile->clone();
    new_tile->setPosition(target_pos);
    MapMergeEntities::transformTileItemsForMerge(
        *new_tile, st.options.offset, st.max_x, st.max_y,
        st.options.translate_fluids, st.src_fluid, st.dst_fluid,
        result.teleports_shifted, result.fluids_translated);
    MapMergeEntities::finalizeClonedTileSpawnsAndCreatures(
        *new_tile, target_pos, st.options.spawn_mode, result.spawns_merged,
        result.creatures_merged);
    MapMergeEntities::remapClonedTileHouseMetadata(
        *st.target_map, *new_tile, target_pos, st.options.house_mode,
        st.house_id_map, st.active_history);
    st.target_map->setTile(target_pos, std::move(new_tile));

    const bool has_src_zone =
        st.merge_zones && st.src_zone_store->hasDataAt(source_pos);
    const bool clear_existing_zones =
        st.dst_zone_store != nullptr && st.options.overwrite_existing &&
        !has_src_zone;
    if (clear_existing_zones) {
      st.zone_clear_targets.push_back(target_pos);
      st.zone_history_targets.push_back(target_pos);
    }
    if (has_src_zone) {
      st.zone_source_positions.push_back(source_pos);
      st.zone_history_targets.push_back(target_pos);
    }
  } else {
    if (!existing_tile->hasGround() && source_tile->hasGround()) {
      auto cloned_ground = source_tile->getGround()->clone();
      MapMergeEntities::transformItemTreeForMerge(
          *cloned_ground, st.options.offset, st.max_x, st.max_y,
          st.options.translate_fluids, st.src_fluid, st.dst_fluid,
          result.teleports_shifted, result.fluids_translated);
      existing_tile->setGround(std::move(cloned_ground));
      if (existing_tile->getGroundBrushId() == Core::InvalidBrushId) {
        existing_tile->setGroundBrushId(source_tile->getGroundBrushId());
      }
    }

    for (const auto &item : source_tile->getItems()) {
      if (!item) {
        continue;
      }
      auto cloned = item->clone();
      MapMergeEntities::transformItemTreeForMerge(
          *cloned, st.options.offset, st.max_x, st.max_y,
          st.options.translate_fluids, st.src_fluid, st.dst_fluid,
          result.teleports_shifted, result.fluids_translated);
      existing_tile->addStackedItem(std::move(cloned));
    }

    MapMergeEntities::mergeTileMetadataAndOpaque(*source_tile, *existing_tile);
    MapMergeEntities::mergeExistingTileHouseMetadata(
        *st.target_map, *source_tile, *existing_tile, target_pos,
        st.options.house_mode, st.house_id_map, st.active_history);
    MapMergeEntities::mergeSpawnsAndCreaturesIntoExistingTile(
        *source_tile, *existing_tile, target_pos, st.options.spawn_mode,
        st.disallow_duplicate_monster_per_tile, &result.warnings,
        result.spawns_merged, result.creatures_merged);

    if (st.merge_zones && st.src_zone_store->hasDataAt(source_pos)) {
      st.zone_source_positions.push_back(source_pos);
      st.zone_history_targets.push_back(target_pos);
    }
  }

  if (result.creatures_merged > creatures_before &&
      st.merged_creature_pos_set.insert(target_pos).second) {
    result.merged_creature_positions.push_back(target_pos);
  }

  if (st.options.spawn_mode != SpawnImportBehavior::DontImport &&
      st.target_map->getFormatProfile().usesSplitSpawns()) {
    if (const Domain::Tile *merged_tile = st.target_map->getTile(target_pos);
        merged_tile && merged_tile->hasSpawn()) {
      st.merged_spawn_positions.push_back(target_pos);
    }
  }

  updateImportedBounds(result, target_pos);
  ++result.tiles_merged;
}

void finalizeMergeExitsAndZones(MergeSessionState &st,
                                MapMergeService::MergeResult &result) {
  // Prune newly inserted houses that received zero tiles (e.g. all house tiles
  // fell out of bounds and were skipped) so we never leave empty orphan houses.
  for (uint32_t inserted_id : st.inserted_house_ids) {
    const Domain::House *house = st.target_map->getHouse(inserted_id);
    if (!house || !house->tiles.empty()) {
      continue;
    }
    if (house->entry_position.isPositive()) {
      if (Domain::Tile *exit_tile = st.target_map->getTile(house->entry_position);
          exit_tile && exit_tile->hasHouseExit(inserted_id)) {
        if (st.active_history) {
          st.active_history->recordTileBefore(house->entry_position, exit_tile);
        }
        if (exit_tile->removeHouseExitId(inserted_id) &&
            !exit_tile->isHouseExit()) {
          exit_tile->setHouseExitBrushId(Core::InvalidBrushId);
        }
      }
    }
    st.target_map->removeHouse(inserted_id);
    if (result.houses_merged > 0) {
      --result.houses_merged;
    }
  }

  if (st.options.house_mode != ImportBehavior::DontImport &&
      !st.house_id_map.empty()) {
    MapMergeEntities::syncHouseExitTiles(*st.target_map, st.house_id_map,
                                         st.active_history);
  }

  if (st.options.spawn_mode != SpawnImportBehavior::DontImport &&
      st.target_map->getFormatProfile().usesSplitSpawns() &&
      !st.merged_spawn_positions.empty()) {
    std::vector<Domain::Position> mixed_centers;
    for (const auto &pos : st.merged_spawn_positions) {
      const Domain::Tile *tile = st.target_map->getTile(pos);
      if (tile && tile->hasSpawn() &&
          MixedSpawnExtractor::hasMixedOrOrphanNpcInSpawn(*st.target_map, pos,
                                                          *tile->getSpawn())) {
        mixed_centers.push_back(pos);
      }
    }
    if (!mixed_centers.empty()) {
      const auto plan =
          MixedSpawnExtractor::planExtraction(*st.target_map, mixed_centers);
      if (!plan.empty()) {
        if (st.active_history) {
          for (const auto &touched : plan.touched_tiles) {
            st.active_history->recordTileBefore(
                touched, st.target_map->getTile(touched));
          }
        }
        std::vector<Domain::Position> applied_positions;
        std::unordered_set<Domain::Position> applied_seen;
        (void)MixedSpawnExtractor::applyPlan(*st.target_map, plan,
                                             applied_positions, applied_seen);
      }
      if (plan.resolved_source_spawns > 0u || plan.extracted_npc_spawns > 0u) {
        result.warnings.push_back(std::format(
            "Auto-split {} mixed Monster/NPC spawn(s) for Canary split-spawn "
            "format ({} dedicated NPC spawn(s) created).",
            plan.resolved_source_spawns, plan.extracted_npc_spawns));
      }
      if (plan.unplaced_orphan_npcs > 0u) {
        result.warnings.push_back(std::format(
            "{} imported NPC(s) could not be given a free adjacent NPC spawn "
            "center; place an NPC spawn manually.",
            plan.unplaced_orphan_npcs));
      }
    }
  }

  std::unique_ptr<Domain::IZoneClipboardPayload> zone_payload;
  if (st.merge_zones && st.src_zone_store &&
      !st.zone_source_positions.empty()) {
    zone_payload = st.src_zone_store->extractClipboardPayload(
        st.zone_source_positions, Domain::Position{0, 0, 0});
  }
  const bool has_zone_payload = (zone_payload && !zone_payload->empty());

  if (st.adopt_zone_store_on_finalize && has_zone_payload &&
      st.dst_zone_store == nullptr) {
    std::optional<IO::ZoneCodecRegistry> default_codecs;
    const IO::ZoneCodecRegistry &codecs =
        IO::resolveZoneCodecRegistry(st.zone_codecs, default_codecs);
    if (const IO::IZoneCodec *codec = codecs.find(st.adopt_zone_system_id)) {
      if (auto created_store = codec->createEmptyStore();
          created_store &&
          created_store->systemId() == st.src_zone_store->systemId()) {
        if (st.active_history) {
          st.active_history->recordMapPropertiesBefore(st.target_map);
        }
        Domain::MapFormatProfile next_profile =
            st.target_map->getFormatProfile();
        next_profile.zone_system_id = st.adopt_zone_system_id;
        st.target_map->setFormatProfile(next_profile);
        st.target_map->setZoneStore(std::move(created_store));
        st.dst_zone_store = st.target_map->getZoneStore();
      }
    }
  }

  if (st.dst_zone_store &&
      (!st.zone_clear_targets.empty() || has_zone_payload)) {
    if (st.active_history) {
      if (!st.zone_history_targets.empty()) {
        st.active_history->recordZonePositionsBefore(st.target_map,
                                                     st.zone_history_targets);
      }
      if (has_zone_payload) {
        st.active_history->recordZoneMetadataBefore(st.target_map);
      }
    }
    if (!st.zone_clear_targets.empty()) {
      st.dst_zone_store->clearPositions(st.zone_clear_targets);
    }
    if (has_zone_payload) {
      result.zones_merged = static_cast<int>(
          st.dst_zone_store->applyClipboardPayloadCounted(
              *zone_payload, st.options.offset, st.options.overwrite_existing,
              st.max_x, st.max_y));
    }
  }
}

class MapMergeTask final : public Core::Jobs::ITimeSlicedTask {
public:
  explicit MapMergeTask(MapMergeService::MergeTaskRequest req)
      : req_(std::move(req)) {
    if (req_.target && req_.target->getMap() && req_.source) {
      bounds_ = MapMergeService::analyzeBounds(
          *req_.target->getMap(), *req_.source, req_.options.offset);
      planned_tiles_ =
          req_.options.expand_to_fit
              ? (bounds_.in_bounds_tiles + bounds_.oob_xy_expandable_tiles)
              : bounds_.in_bounds_tiles;
      noop_oob_ = (bounds_.total_tiles > 0u && planned_tiles_ == 0u);
      use_history_ =
          (req_.history != nullptr && !noop_oob_ &&
           planned_tiles_ <= req_.options.max_undo_tiles);
      over_undo_budget_ =
          (req_.history != nullptr && !noop_oob_ &&
           planned_tiles_ > req_.options.max_undo_tiles);
    }
  }

  [[nodiscard]] std::string title() const override { return "Merging Map"; }

  [[nodiscard]] bool isCancellable() const noexcept override {
    return use_history_ || noop_oob_;
  }

  bool begin(Core::UserFeedback::IProgressReporter &reporter) override {
    if (!req_.target || !req_.target->getMap() || !req_.source) {
      result_.error = "Target or source map is null.";
      error_ = result_.error;
      if (req_.result) {
        *req_.result = result_;
      }
      return false;
    }

    if (noop_oob_) {
      result_.tiles_skipped = static_cast<int>(bounds_.total_tiles);
      reporter.report(1.0f, "No tiles within target bounds.");
      return true;
    }

    st_.target_map = req_.target->getMap();
    st_.source = req_.source.get();
    st_.options = req_.options;
    st_.active_history = use_history_ ? req_.history : nullptr;
    st_.zone_codecs = req_.zone_codecs;

    if (st_.active_history) {
      st_.active_history->beginOperation(
          "Import Map", Domain::History::ActionType::ImportMap);
      st_.active_history->reserveTiles(planned_tiles_);
      history_op_active_ = true;
    }

    prepareMergeEntitiesAndZones(st_, bounds_, result_);

    source_chunks_.clear();
    req_.source->forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
      if (!chunk || chunk->isEmpty()) {
        return;
      }
      source_chunks_.push_back(Domain::ChunkCoord{
          Domain::floorDivChunk(chunk->world_x),
          Domain::floorDivChunk(chunk->world_y),
          z,
      });
    });
    cursor_ = 0u;
    finalized_ = false;

    reporter.report(0.0f, "Merging map tiles...",
                    std::format("0 / {} chunks", source_chunks_.size()));
    return true;
  }

  Core::Jobs::TaskStepStatus
  step(Duration budget,
       Core::UserFeedback::IProgressReporter &reporter) override {
    if (reporter.isCancelled()) {
      return Core::Jobs::TaskStepStatus::Cancelled;
    }
    if (noop_oob_) {
      return Core::Jobs::TaskStepStatus::Completed;
    }

    const auto deadline = Clock::now() + budget;
    while (cursor_ < source_chunks_.size()) {
      if (reporter.isCancelled()) {
        return Core::Jobs::TaskStepStatus::Cancelled;
      }
      const Domain::ChunkCoord coord = source_chunks_[cursor_++];
      if (const Domain::Chunk *src_chunk =
              req_.source->getChunk(coord.x, coord.y, coord.z);
          src_chunk && !src_chunk->isEmpty()) {
        src_chunk->forEachTile([&](const Domain::Tile *source_tile) {
          mergeSingleSourceTile(st_, source_tile, result_);
        });
      }

      const float frac = static_cast<float>(cursor_) /
                         static_cast<float>(source_chunks_.size());
      reporter.report(
          frac * 0.95f, "Merging map tiles...",
          std::format("{} / {} chunks ({} tiles merged)", cursor_,
                      source_chunks_.size(), result_.tiles_merged));

      if (budget <= Duration::zero() || Clock::now() >= deadline) {
        break;
      }
    }

    if (cursor_ < source_chunks_.size()) {
      return Core::Jobs::TaskStepStatus::Running;
    }

    if (!finalized_) {
      finalized_ = true;
      finalizeMergeExitsAndZones(st_, result_);
    }
    reporter.report(1.0f, "Finalizing import...");
    return Core::Jobs::TaskStepStatus::Completed;
  }

  void commit() override {
    Domain::ChunkedMap *target_map = req_.target ? req_.target->getMap() : nullptr;
    if (target_map && !noop_oob_) {
      if (result_.hasMutations()) {
        target_map->markChanged();
        if (st_.active_history && history_op_active_) {
          st_.active_history->endOperation(target_map);
        } else if (over_undo_budget_ && req_.history) {
          req_.history->clear();
          result_.history_cleared = true;
        }
        req_.target->setModified(true);
      } else if (st_.active_history && history_op_active_) {
        st_.active_history->cancelOperation();
      }
    }
    history_op_active_ = false;
    result_.success = true;
    if (req_.result) {
      *req_.result = result_;
    }
  }

  void cancel() override {
    Domain::ChunkedMap *target_map = req_.target ? req_.target->getMap() : nullptr;
    if (target_map && st_.active_history && history_op_active_) {
      std::vector<Domain::Position> restored;
      const Domain::ItemDefinitionStore *store = req_.item_store;
      if (!store && req_.target && req_.target->getClientData()) {
        store = &req_.target->getClientData()->getItemDefinitionStore();
      }
      st_.active_history->rollbackOperation(target_map, store, &restored);
      if (req_.on_rollback_positions && !restored.empty()) {
        req_.on_rollback_positions(restored);
      }
    } else if (over_undo_budget_ && req_.history && result_.hasMutations()) {
      req_.history->clear();
      result_.history_cleared = true;
    }
    history_op_active_ = false;
    result_.success = false;
    if (req_.result) {
      *req_.result = result_;
    }
  }

  [[nodiscard]] std::string error() const override { return error_; }

private:
  MapMergeService::MergeTaskRequest req_;
  MapMergeService::BoundsAnalysis bounds_{};
  size_t planned_tiles_ = 0u;
  bool noop_oob_ = false;
  bool use_history_ = false;
  bool over_undo_budget_ = false;
  bool history_op_active_ = false;
  bool finalized_ = false;

  MergeSessionState st_{};
  std::vector<Domain::ChunkCoord> source_chunks_;
  size_t cursor_ = 0u;
  MapMergeService::MergeResult result_{};
  std::string error_;
};

} // namespace

MapMergeService::BoundsAnalysis MapMergeService::analyzeBounds(
    const Domain::ChunkedMap &target_map,
    const Domain::ChunkedMap &source,
    const Domain::Position &offset) {
  BoundsAnalysis out;
  const uint16_t cur_w = target_map.getWidth();
  const uint16_t cur_h = target_map.getHeight();
  const int32_t cur_max_x =
      cur_w > 0 ? static_cast<int32_t>(cur_w) - 1 : Config::Map::MAX_SIZE - 1;
  const int32_t cur_max_y =
      cur_h > 0 ? static_cast<int32_t>(cur_h) - 1 : Config::Map::MAX_SIZE - 1;
  out.required_width = cur_w;
  out.required_height = cur_h;

  source.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    ++out.total_tiles;
    const auto &pos = tile->getPosition();
    const int64_t tx = static_cast<int64_t>(pos.x) + offset.x;
    const int64_t ty = static_cast<int64_t>(pos.y) + offset.y;
    const int64_t tz = static_cast<int64_t>(pos.z) + offset.z;

    if (tx < 0 || ty < 0 || tz < Domain::ChunkedMap::FLOOR_MIN ||
        tz > Domain::ChunkedMap::FLOOR_MAX || tx >= Config::Map::MAX_SIZE ||
        ty >= Config::Map::MAX_SIZE) {
      ++out.oob_unrecoverable_tiles;
      return;
    }

    if (tx <= cur_max_x && ty <= cur_max_y) {
      ++out.in_bounds_tiles;
      return;
    }

    ++out.oob_xy_expandable_tiles;
    const uint16_t req_x = static_cast<uint16_t>(
        std::min<int64_t>(Config::Map::MAX_SIZE, tx + 1));
    const uint16_t req_y = static_cast<uint16_t>(
        std::min<int64_t>(Config::Map::MAX_SIZE, ty + 1));
    out.required_width = std::max(out.required_width, req_x);
    out.required_height = std::max(out.required_height, req_y);
  });

  out.can_expand_to_fit =
      out.oob_xy_expandable_tiles > 0u &&
      (out.required_width > cur_w || out.required_height > cur_h);
  return out;
}

MapMergeService::MergeResult MapMergeService::merge(
    Core::IMapDocumentView &target,
    const Domain::ChunkedMap &source,
    const MergeOptions &options,
    Domain::History::HistoryManager *history) {
  auto result = std::make_shared<MergeResult>();
  auto task = createMergeTask({
      .target = &target,
      .source = std::shared_ptr<const Domain::ChunkedMap>(
          std::shared_ptr<void>{}, &source),
      .options = options,
      .history = history,
      .result = result,
  });
  (void)Core::Jobs::runTaskSynchronously(*task);
  if (result->success) {
    spdlog::info(
        "Map merge complete: {} tiles merged, {} skipped, {} towns, {} houses, "
        "{} spawns, {} creatures, {} waypoints, {} zones (history_cleared={})",
        result->tiles_merged, result->tiles_skipped, result->towns_merged,
        result->houses_merged, result->spawns_merged, result->creatures_merged,
        result->waypoints_merged, result->zones_merged,
        result->history_cleared);
  }
  return *result;
}

std::unique_ptr<Core::Jobs::ITimeSlicedTask>
MapMergeService::createMergeTask(MergeTaskRequest request) {
  return std::make_unique<MapMergeTask>(std::move(request));
}

} // namespace MapEditor::Services
