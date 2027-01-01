#include "Core/Config.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/UnreachableTilesService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestEntry.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace {

using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::House;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::ItemTypeEnum;
using MapEditor::Domain::Position;
using MapEditor::Domain::Tile;
using MapEditor::Domain::TileFlag;
using MapEditor::Services::ClientDataService;
using MapEditor::Services::MapBackupService;
using MapEditor::Services::SnapshotOptions;
using MapEditor::Services::SnapshotResult;
using MapEditor::Services::UnreachableFloorScope;
using MapEditor::Services::UnreachableTilesAnalysisResult;
using MapEditor::Services::UnreachableTilesRemoveResult;
using MapEditor::Services::UnreachableTilesService;
using MapEditor::Services::UnreachableTilesSettings;
using MapEditor::Services::Selection::SelectionService;

constexpr uint32_t kWalkableGroundId = 100;
constexpr uint32_t kBlockingGroundId = 101;
constexpr uint32_t kPartialGroundId = 102;
constexpr uint32_t kPathBlockGroundId = 103;
constexpr uint32_t kTrashGroundId = 104;
constexpr uint32_t kWallItemId = 200;
constexpr uint32_t kBlockingPropId = 201;
constexpr uint32_t kPathBlockPropId = 202;
constexpr uint32_t kTrashPropId = 203;
constexpr uint32_t kPassableDecorId = 204;
constexpr uint32_t kNonGroundItemId = 205;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void populateCatalog(ClientDataService &cd) {
  std::vector<ItemType> items;

  auto addItem = [&](uint32_t sid, ItemGroup group, ItemFlag flags,
                     ItemTypeEnum type = ItemTypeEnum::None,
                     int8_t top_order = 0) {
    ItemType t;
    t.server_id = sid;
    t.client_id = sid;
    t.group = group;
    t.flags = flags;
    t.item_type = type;
    t.always_on_top_order = top_order;
    items.push_back(std::move(t));
  };

  addItem(kWalkableGroundId, ItemGroup::Ground, ItemFlag::FullTile);
  addItem(kBlockingGroundId, ItemGroup::Ground,
          ItemFlag::FullTile | ItemFlag::Unpassable);
  addItem(kPartialGroundId, ItemGroup::Ground, ItemFlag::None);
  addItem(kPathBlockGroundId, ItemGroup::Ground,
          ItemFlag::FullTile | ItemFlag::BlockPathfinder);
  addItem(kTrashGroundId, ItemGroup::Ground, ItemFlag::FullTile,
          ItemTypeEnum::TrashHolder);
  addItem(kWallItemId, ItemGroup::None,
          ItemFlag::Unpassable | ItemFlag::BlockMissiles, ItemTypeEnum::None,
          2);
  addItem(kBlockingPropId, ItemGroup::None, ItemFlag::Unpassable);
  addItem(kPathBlockPropId, ItemGroup::None, ItemFlag::BlockPathfinder);
  addItem(kTrashPropId, ItemGroup::None, ItemFlag::None,
          ItemTypeEnum::TrashHolder);
  addItem(kPassableDecorId, ItemGroup::None, ItemFlag::None);
  addItem(kNonGroundItemId, ItemGroup::None, ItemFlag::FullTile);

  cd.getMutableItemDefinitionStore().setItems(std::move(items));
}

Tile *placeGroundTile(ChunkedMap &map, const ClientDataService &cd,
                      const Position &pos, uint32_t ground_id) {
  Tile *tile = map.getOrCreateTile(pos);
  const ItemType *type = cd.getItemTypeByServerId(ground_id);
  tile->emplaceGround(ground_id, type);
  return tile;
}

void placeStackedItem(Tile *tile, const ClientDataService &cd,
                      uint32_t item_id) {
  auto item = std::make_unique<Item>(item_id);
  item->setType(cd.getItemTypeByServerId(item_id));
  tile->addStackedItem(std::move(item));
}

bool containsPos(const std::vector<Position> &list, const Position &target) {
  for (const auto &p : list) {
    if (p == target) {
      return true;
    }
  }
  return false;
}

struct ScopedTempDir {
  std::filesystem::path path;

  explicit ScopedTempDir(std::string_view tag) {
    const auto now =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           MapEditor::Utils::toUtf8Path(std::format("tme_unreachable_{}_{}", tag, now));
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    if (ec) {
      throw std::runtime_error(std::format(
          "Failed to create temp dir: {}", MapEditor::Utils::formatErrorCode(ec)));
    }
  }

  ~ScopedTempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

struct CancellingReporter final
    : MapEditor::Core::UserFeedback::IProgressReporter {
  int cancel_after_calls = 0;
  int calls = 0;
  bool cancelled = false;

  void report(float, std::string_view, std::string_view) override {
    if (++calls >= cancel_after_calls) {
      cancelled = true;
    }
  }
  void setIndeterminate(std::string_view) override {}
  [[nodiscard]] bool isCancelled() const noexcept override { return cancelled; }
};

void testWalkabilityPredicates(const ClientDataService &cd) {
  ChunkedMap map;

  require(!UnreachableTilesService::isWalkableViewpoint(nullptr, &cd),
          "Null tile must not be walkable.");

  // Empty tile shell
  Tile *empty_tile = map.getOrCreateTile(Position(0, 0, 7));
  require(!UnreachableTilesService::isWalkableViewpoint(empty_tile, &cd),
          "Empty tile must not be walkable.");

  // Ground classifications
  require(UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(1, 0, 7), kWalkableGroundId),
              &cd),
          "Full walkable ground must be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(2, 0, 7), kBlockingGroundId),
              &cd),
          "Unpassable ground must not be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(3, 0, 7), kPartialGroundId),
              &cd),
          "Non-FullTile ground must not be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(4, 0, 7), kPathBlockGroundId),
              &cd),
          "BlockPathfinder ground must not be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(5, 0, 7), kTrashGroundId), &cd),
          "TrashHolder ground (water/lava/swamp/tar) must not be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(6, 0, 7), kNonGroundItemId),
              &cd),
          "Non-ground ItemGroup must not be walkable.");
  require(!UnreachableTilesService::isWalkableViewpoint(
              placeGroundTile(map, cd, Position(7, 0, 7), 9999u), &cd),
          "Unknown ground ID must not be walkable.");

  // Stacked item classifications
  Tile *with_decor =
      placeGroundTile(map, cd, Position(10, 0, 7), kWalkableGroundId);
  placeStackedItem(with_decor, cd, kPassableDecorId);
  require(UnreachableTilesService::isWalkableViewpoint(with_decor, &cd),
          "Passable decor on walkable ground must stay walkable.");

  Tile *with_wall =
      placeGroundTile(map, cd, Position(11, 0, 7), kWalkableGroundId);
  placeStackedItem(with_wall, cd, kWallItemId);
  require(!UnreachableTilesService::isWalkableViewpoint(with_wall, &cd),
          "Wall item must make tile non-walkable.");

  Tile *with_block_prop =
      placeGroundTile(map, cd, Position(12, 0, 7), kWalkableGroundId);
  placeStackedItem(with_block_prop, cd, kBlockingPropId);
  require(!UnreachableTilesService::isWalkableViewpoint(with_block_prop, &cd),
          "Unpassable stacked item must make tile non-walkable.");

  Tile *with_pathblock =
      placeGroundTile(map, cd, Position(13, 0, 7), kWalkableGroundId);
  placeStackedItem(with_pathblock, cd, kPathBlockPropId);
  require(!UnreachableTilesService::isWalkableViewpoint(with_pathblock, &cd),
          "BlockPathfinder stacked item must make tile non-walkable.");

  Tile *with_trash =
      placeGroundTile(map, cd, Position(14, 0, 7), kWalkableGroundId);
  placeStackedItem(with_trash, cd, kTrashPropId);
  require(!UnreachableTilesService::isWalkableViewpoint(with_trash, &cd),
          "TrashHolder stacked item must make tile non-walkable.");
}

void testViewportDilationAndSafetyMargin(const ClientDataService &cd) {
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  const Position viewpoint(100, 100, 7);
  placeGroundTile(map, cd, viewpoint, kWalkableGroundId);

  // Standard 15x11 + safety_margin 2 => rx = 7 + 2 = 9, ry = 5 + 2 = 7
  const Position rx_inside(109, 100, 7);
  const Position rx_outside(110, 100, 7);
  const Position ry_inside(100, 107, 7);
  const Position ry_outside(100, 108, 7);
  const Position neg_rx_inside(91, 100, 7);
  const Position neg_rx_outside(90, 100, 7);
  const Position isolated_island(220, 220, 7);

  for (const auto &p : {rx_inside, rx_outside, ry_inside, ry_outside,
                        neg_rx_inside, neg_rx_outside, isolated_island}) {
    placeGroundTile(map, cd, p, kBlockingGroundId);
  }

  UnreachableTilesSettings std_settings{};
  const auto std_res =
      UnreachableTilesService::findUnreachableTiles(map, std_settings, &cd);

  require(!containsPos(std_res.positions_to_remove, viewpoint),
          "Walkable viewpoint must never be removed.");
  require(!containsPos(std_res.positions_to_remove, rx_inside),
          "Tile at dx=+9 must be kept with standard 15x11 margin=2.");
  require(containsPos(std_res.positions_to_remove, rx_outside),
          "Tile at dx=+10 must be removed with standard 15x11 margin=2.");
  require(!containsPos(std_res.positions_to_remove, neg_rx_inside),
          "Tile at dx=-9 must be kept with standard 15x11 margin=2.");
  require(containsPos(std_res.positions_to_remove, neg_rx_outside),
          "Tile at dx=-10 must be removed with standard 15x11 margin=2.");
  require(!containsPos(std_res.positions_to_remove, ry_inside),
          "Tile at dy=+7 must be kept with standard 15x11 margin=2.");
  require(containsPos(std_res.positions_to_remove, ry_outside),
          "Tile at dy=+8 must be removed with standard 15x11 margin=2.");
  require(containsPos(std_res.positions_to_remove, isolated_island),
          "Isolated far blocking tile must be removed.");

  // Custom 26x11 + margin 0 => rx = 13, ry = 5
  UnreachableTilesSettings custom{};
  custom.viewport_width = 26;
  custom.viewport_height = 11;
  custom.safety_margin = 0;
  const Position custom_x_in(113, 100, 7);
  const Position custom_x_out(114, 100, 7);
  placeGroundTile(map, cd, custom_x_in, kBlockingGroundId);
  placeGroundTile(map, cd, custom_x_out, kBlockingGroundId);

  const auto custom_res =
      UnreachableTilesService::findUnreachableTiles(map, custom, &cd);
  require(!containsPos(custom_res.positions_to_remove, custom_x_in),
          "Custom 26x11 margin=0 must keep dx=13.");
  require(containsPos(custom_res.positions_to_remove, custom_x_out),
          "Custom 26x11 margin=0 must remove dx=14.");
  require(containsPos(custom_res.positions_to_remove, ry_inside),
          "Custom 26x11 margin=0 must remove dy=7 (ry=5).");
}

void testMultiFloorVisibilityAndScope(const ClientDataService &cd) {
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  // Surface isometric projection:
  // Viewer at (100, 100, 7), target at z=6 -> dz = 6 - 7 = -1.
  // Screen X delta = (pos.x + dz) - wt.x = (pos.x - 1) - 100.
  // With rx = 9: pos.x = 110 -> |109 - 100| = 9 (VISIBLE on +X!)
  //              pos.x = 91  -> |90  - 100| = 10 (OUTSIDE on -X!)
  const Position surface_viewer(100, 100, 7);
  const Position roof_east_visible(110, 100, 6);
  const Position roof_west_hidden(91, 100, 6);
  const Position isolated_surface(220, 220, 7);

  placeGroundTile(map, cd, surface_viewer, kWalkableGroundId);
  placeGroundTile(map, cd, roof_east_visible, kBlockingGroundId);
  placeGroundTile(map, cd, roof_west_hidden, kBlockingGroundId);
  placeGroundTile(map, cd, isolated_surface, kBlockingGroundId);

  // Underground +/-2 window (dz = 0) with no leakage from surface z=7.
  const Position ug_viewer(50, 50, 10);
  const Position ug_minus2(50, 50, 8);
  const Position ug_plus2(50, 50, 12);
  const Position ug_plus3(50, 50, 13);
  const Position ug_under_surface(100, 100, 8);

  placeGroundTile(map, cd, ug_viewer, kWalkableGroundId);
  placeGroundTile(map, cd, ug_minus2, kBlockingGroundId);
  placeGroundTile(map, cd, ug_plus2, kBlockingGroundId);
  placeGroundTile(map, cd, ug_plus3, kBlockingGroundId);
  placeGroundTile(map, cd, ug_under_surface, kBlockingGroundId);

  // multi_floor = true, All
  UnreachableTilesSettings mf_all{};
  mf_all.multi_floor = true;
  mf_all.floor_scope = UnreachableFloorScope::All;
  const auto res_all =
      UnreachableTilesService::findUnreachableTiles(map, mf_all, &cd);

  require(!containsPos(res_all.positions_to_remove, roof_east_visible),
          "Surface z=6 roof at dx=+10 must be visible from z=7 via dz=-1.");
  require(containsPos(res_all.positions_to_remove, roof_west_hidden),
          "Surface z=6 roof at dx=-9 must be hidden from z=7 via dz=-1.");
  require(!containsPos(res_all.positions_to_remove, ug_minus2),
          "Underground z=8 must be visible from walkable z=10 (within +/-2).");
  require(!containsPos(res_all.positions_to_remove, ug_plus2),
          "Underground z=12 must be visible from walkable z=10 (within +/-2).");
  require(containsPos(res_all.positions_to_remove, ug_plus3),
          "Underground z=13 must NOT be visible from z=10 (outside +/-2).");
  require(containsPos(res_all.positions_to_remove, ug_under_surface),
          "Underground z=8 must NOT be seen from surface z=7.");

  // multi_floor = false
  UnreachableTilesSettings single_floor = mf_all;
  single_floor.multi_floor = false;
  const auto res_single =
      UnreachableTilesService::findUnreachableTiles(map, single_floor, &cd);
  require(containsPos(res_single.positions_to_remove, roof_east_visible),
          "With multi_floor=false, z=6 tile must not be seen from z=7.");
  require(containsPos(res_single.positions_to_remove, ug_minus2),
          "With multi_floor=false, z=8 tile must not be seen from z=10.");

  // FloorScope::SurfaceOnly
  UnreachableTilesSettings surface_only = mf_all;
  surface_only.floor_scope = UnreachableFloorScope::SurfaceOnly;
  const auto res_surface =
      UnreachableTilesService::findUnreachableTiles(map, surface_only, &cd);
  require(containsPos(res_surface.positions_to_remove, isolated_surface),
          "SurfaceOnly must report unreachable surface tiles.");
  require(!containsPos(res_surface.positions_to_remove, ug_plus3),
          "SurfaceOnly must leave underground tiles untouched.");

  // FloorScope::UndergroundOnly
  UnreachableTilesSettings ug_only = mf_all;
  ug_only.floor_scope = UnreachableFloorScope::UndergroundOnly;
  const auto res_ug =
      UnreachableTilesService::findUnreachableTiles(map, ug_only, &cd);
  require(!containsPos(res_ug.positions_to_remove, isolated_surface),
          "UndergroundOnly must leave surface tiles untouched.");
  require(containsPos(res_ug.positions_to_remove, ug_plus3),
          "UndergroundOnly must report unreachable underground tiles.");
}

void testProtectedAndNonGroundContent(const ClientDataService &cd) {
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  // Completely isolated walkable tile must stay protected.
  const Position lonely_walkable(10, 10, 7);
  placeGroundTile(map, cd, lonely_walkable, kWalkableGroundId);

  // Empty tile shell has no content and must not be marked.
  const Position empty_shell(150, 150, 7);
  (void)map.getOrCreateTile(empty_shell);

  // Non-ground flag-only / house-exit-only / zone-only tiles count as
  // non-empty content (matching RME Redux Tile::size() > 0).
  const Position flag_only(160, 150, 7);
  map.getOrCreateTile(flag_only)->addFlag(TileFlag::ProtectionZone);

  const Position exit_only(165, 150, 7);
  (void)map.getOrCreateTile(exit_only)->addHouseExitId(42u);

  const Position zone_only(170, 150, 7);
  auto zone_store = std::make_unique<MapEditor::Domain::CanaryZoneStore>();
  zone_store->addZone(7u, "Arena");
  zone_store->addZoneId(zone_only, 7u);
  map.setZoneStore(std::move(zone_store));
  (void)map.getOrCreateTile(zone_only);

  const auto res = UnreachableTilesService::findUnreachableTiles(
      map, UnreachableTilesSettings{}, &cd);
  require(!containsPos(res.positions_to_remove, lonely_walkable),
          "Isolated walkable tile must never be removed.");
  require(!containsPos(res.positions_to_remove, empty_shell),
          "Empty tile shell must not be flagged.");
  require(containsPos(res.positions_to_remove, flag_only),
          "Unreachable flag-only tile must be flagged.");
  require(containsPos(res.positions_to_remove, exit_only),
          "Unreachable house-exit-only tile must be flagged.");
  require(containsPos(res.positions_to_remove, zone_only),
          "Unreachable zone-only tile must be flagged.");
}

void testCancellationRollbackAndUndoRedo(const ClientDataService &cd) {
  ChunkedMap map;
  map.createNew(256, 256, 1098);

  auto zone_store = std::make_unique<MapEditor::Domain::CanaryZoneStore>();
  zone_store->addZone(3u, "Secret");
  map.setZoneStore(std::move(zone_store));

  auto house = std::make_unique<House>(77u);
  house->name = "Hidden House";
  map.addHouse(std::move(house));

  const Position keep_pos(10, 10, 7);
  placeGroundTile(map, cd, keep_pos, kWalkableGroundId);

  std::vector<Position> targets;
  for (int i = 0; i < 6; ++i) {
    const Position p(180 + i * 2, 180, 7);
    Tile *t = placeGroundTile(map, cd, p, kBlockingGroundId);
    if (i == 0) {
      t->setHouseId(77u);
      map.addHouseTile(77u, p);
      (void)t->addHouseExitId(77u);
      map.getHouse(77u)->entry_position = p;
    }
    if (i == 1) {
      map.getCanaryZoneStore()->addZoneId(p, 3u);
    }
    targets.push_back(p);
  }

  SelectionService selection;
  selection.selectTile(&map, keep_pos);
  selection.selectTile(&map, targets[0]);
  selection.selectTile(&map, targets[1]);

  HistoryManager history;

  // 1. Mid-operation find cancellation
  {
    auto find_res = std::make_shared<UnreachableTilesAnalysisResult>();
    auto find_task = UnreachableTilesService::createFindTask({
        .map = &map,
        .client_data = &cd,
        .settings = UnreachableTilesSettings{},
        .result = find_res,
    });
    CancellingReporter reporter;
    reporter.cancel_after_calls = 1;
    require(find_task->begin(reporter), "Find task begin must succeed.");
    const auto status =
        find_task->step(std::chrono::nanoseconds(0), reporter);
    require(status == MapEditor::Core::Jobs::TaskStepStatus::Cancelled,
            "Find task must honour cancellation.");
    find_task->cancel();
    require(find_res->positions_to_remove.empty(),
            "Cancelled find task must not emit partial results.");
  }

  // 2. Mid-operation removal cancellation rolls back tiles AND leaves selection intact.
  {
    auto rem_res = std::make_shared<UnreachableTilesRemoveResult>();
    auto rem_task = UnreachableTilesService::createRemoveTask({
        .map = &map,
        .history = &history,
        .selection = &selection,
        .client_data = &cd,
        .positions_to_remove = targets,
        .result = rem_res,
        .on_positions_invalidated = {},
    });
    CancellingReporter reporter;
    reporter.cancel_after_calls = 100; // Driven explicitly mid-operation below
    require(rem_task->begin(reporter), "Remove task begin must succeed.");
    const auto first_status =
        rem_task->step(std::chrono::nanoseconds(0), reporter);
    require(first_status == MapEditor::Core::Jobs::TaskStepStatus::Running,
            "Remove task with 0ns budget must yield mid-operation.");
    require(map.getTile(targets[0]) == nullptr,
            "First step must have actually removed tile 0 before cancel.");
    require(map.getHouse(77u)->entry_position == Position{},
            "First step must clear dangling house entry_position.");

    reporter.cancelled = true;
    const auto cancel_status =
        rem_task->step(std::chrono::nanoseconds(0), reporter);
    require(cancel_status == MapEditor::Core::Jobs::TaskStepStatus::Cancelled,
            "Remove task must stop when cancelled.");
    rem_task->cancel();

    require(rem_res->tiles_removed == 0u,
            "Cancelled remove task must report zero committed removals.");
    for (const auto &p : targets) {
      require(map.getTile(p) != nullptr,
              "Cancelled remove task must roll back every removed tile.");
    }
    require(selection.hasSelectionAt(keep_pos) &&
                selection.hasSelectionAt(targets[0]) &&
                selection.hasSelectionAt(targets[1]),
            "Cancelled remove task must leave selection untouched.");
    require(map.getHouse(77u) != nullptr &&
                containsPos(map.getHouse(77u)->tiles, targets[0]),
            "Cancelled remove task must restore house tile membership.");
    require(map.getHouse(77u)->entry_position == targets[0],
            "Cancelled remove task must restore house entry_position.");
    require(map.getZoneStore()->hasDataAt(targets[1]),
            "Cancelled remove task must restore zone data.");
    require(!history.canUndo(),
            "Cancelled remove task must not push an undo entry.");
  }

  // 3. Full commit + undo() + redo() round-trip parity (incl. selection, house, exit, zone).
  {
    const auto analysis = UnreachableTilesService::findUnreachableTiles(
        map, UnreachableTilesSettings{}, &cd);
    require(analysis.positions_to_remove.size() == targets.size(),
            "Expected all 6 isolated blocking tiles to be detected.");

    const auto committed = UnreachableTilesService::removeUnreachableTiles(
        map, history, &selection, analysis.positions_to_remove, &cd);
    require(committed.tiles_removed == targets.size(),
            "All detected unreachable tiles must be removed.");
    require(map.getTile(keep_pos) != nullptr,
            "Reachable viewpoint must remain.");
    for (const auto &p : targets) {
      require(map.getTile(p) == nullptr, "Unreachable tile must be removed.");
    }
    require(selection.hasSelectionAt(keep_pos),
            "Reachable selected tile must stay selected.");
    require(!selection.hasSelectionAt(targets[0]) &&
                !selection.hasSelectionAt(targets[1]),
            "Removed tiles must be deselected so selection never dangles.");
    require(!containsPos(map.getHouse(77u)->tiles, targets[0]),
            "House tile list must drop removed tile.");
    require(map.getHouse(77u)->entry_position == Position{},
            "Committed removal must clear dangling house entry_position.");
    require(!map.getZoneStore()->hasDataAt(targets[1]),
            "Zone store must drop removed tile zone entry.");
    require(history.canUndo(), "Committed removal must be undoable.");

    (void)history.undo(&map, &cd.getItemDefinitionStore(), &selection);
    for (const auto &p : targets) {
      require(map.getTile(p) != nullptr, "Undo must restore removed tiles.");
    }
    require(selection.hasSelectionAt(targets[0]) &&
                selection.hasSelectionAt(targets[1]),
            "Undo must restore selection on restored tiles.");
    require(containsPos(map.getHouse(77u)->tiles, targets[0]),
            "Undo must restore house tile membership.");
    require(map.getHouse(77u)->entry_position == targets[0],
            "Undo must restore house entry_position.");
    require(map.getZoneStore()->hasDataAt(targets[1]),
            "Undo must restore zone entry.");

    (void)history.redo(&map, &cd.getItemDefinitionStore(), &selection);
    for (const auto &p : targets) {
      require(map.getTile(p) == nullptr, "Redo must remove tiles again.");
    }
    require(selection.hasSelectionAt(keep_pos) &&
                !selection.hasSelectionAt(targets[0]) &&
                !selection.hasSelectionAt(targets[1]),
            "Redo must clean selection again while preserving reachable tile.");
    require(!containsPos(map.getHouse(77u)->tiles, targets[0]),
            "Redo must update house tile list again.");
    require(map.getHouse(77u)->entry_position == Position{},
            "Redo must clear house entry_position again.");
    require(!map.getZoneStore()->hasDataAt(targets[1]),
            "Redo must clear zone entry again.");
  }
}

void testBackupSnapshotCreationAndUnnamedSkip(const ClientDataService &cd) {
  ScopedTempDir tmp("backup");
  ChunkedMap map;
  map.createNew(128, 128, 1098);
  placeGroundTile(map, cd, Position(10, 10, 7), kWalkableGroundId);
  placeGroundTile(map, cd, Position(90, 90, 7), kBlockingGroundId);

  // Unnamed map skips backup cleanly without error.
  {
    const SnapshotResult skip_res = MapBackupService::createSnapshot(
        map, SnapshotOptions{
                 .source_path = {},
                 .operation_tag = "unreachable_clean",
                 .client_data = &cd,
                 .is_cancelled = {},
             });
    require(skip_res.skipped && !skip_res.success && skip_res.error.empty(),
            "Unnamed map snapshot must skip cleanly without error.");
  }

  // Named on-disk map creates a readable backup snapshot without altering map.
  const std::filesystem::path src_path = tmp.path / "test_world.otbm";
  HistoryManager history;
  SelectionService selection;
  UnreachableTilesSettings settings{};
  settings.create_backup = true;

  const auto clean_res = UnreachableTilesService::cleanUnreachableTiles(
      map, history, &selection, settings, &cd, nullptr, nullptr, src_path);
  require(clean_res.error_message.empty(),
          std::format("cleanUnreachableTiles failed: {}",
                      clean_res.error_message));
  require(clean_res.backup_created && !clean_res.backup_path.empty(),
          "Expected backup snapshot to be created for named path.");
  require(std::filesystem::is_regular_file(clean_res.backup_path),
          "Backup snapshot file must exist on disk.");
  require(clean_res.tiles_removed == 1u,
          "Expected 1 unreachable tile removed.");
  require(map.getTile(Position(90, 90, 7)) == nullptr,
          "Live map must have unreachable tile removed.");

  // Verify the backup snapshot still contains the removed tile.
  const auto load_res = MapEditor::IO::OtbmReader::read(
      clean_res.backup_path, &cd.getItemDefinitionStore());
  require(load_res.success && load_res.map != nullptr,
          std::format("Backup OTBM must be readable: {}", load_res.error));
  require(load_res.map->getTile(Position(10, 10, 7)) != nullptr &&
              load_res.map->getTile(Position(90, 90, 7)) != nullptr,
          "Backup snapshot must preserve tiles removed from live map.");
}

} // namespace

TME_TEST_MAIN(UnreachableTilesServiceTests) {
  try {
    ClientDataService cd;
    populateCatalog(cd);
    testWalkabilityPredicates(cd);
    testViewportDilationAndSafetyMargin(cd);
    testMultiFloorVisibilityAndScope(cd);
    testProtectedAndNonGroundContent(cd);
    testCancellationRollbackAndUndoRedo(cd);
    testBackupSnapshotCreationAndUnnamedSkip(cd);
    std::cout << "UnreachableTilesServiceTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "UnreachableTilesServiceTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
