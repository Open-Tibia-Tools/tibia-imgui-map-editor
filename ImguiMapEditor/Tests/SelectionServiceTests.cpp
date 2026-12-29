#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/ISelectionObserver.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace {

using MapEditor::Core::FloorVisibilityMode;
using MapEditor::Services::Selection::FloorRange;
using MapEditor::Services::Selection::SelectionOperationMode;
using MapEditor::Services::Selection::getCompensatedFloorShift;
using MapEditor::Services::Selection::getFloorRange;
using MapEditor::Services::Selection::hasSelectionInTileStack;
using MapEditor::Services::Selection::selectBoxRegion;
using MapEditor::Services::Selection::selectTileStackAcrossFloors;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Creature;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Position;
using MapEditor::Domain::SelectionFloorScope;
using MapEditor::Domain::SelectionSettings;
using MapEditor::Domain::Spawn;
using MapEditor::Domain::Selection::EntityId;
using MapEditor::Domain::Selection::EntityType;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::Domain::Selection::SelectionFilter;
using MapEditor::Services::ViewSettings;
using MapEditor::Services::Selection::ISelectionObserver;
using MapEditor::Services::Selection::ScopedSelectionObserver;
using MapEditor::Services::Selection::SelectionService;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class CountingObserver final : public ISelectionObserver {
public:
  size_t changed = 0;
  size_t cleared = 0;
  size_t destroyed = 0;
  const SelectionService *last_destroyed = nullptr;
  std::vector<SelectionEntry> last_added;
  std::vector<SelectionEntry> last_removed;

  void onSelectionChanged(const std::vector<SelectionEntry> &added,
                          const std::vector<SelectionEntry> &removed) override {
    ++changed;
    last_added = added;
    last_removed = removed;
  }
  void onSelectionCleared() override { ++cleared; }
  void onSelectionServiceDestroyed(const SelectionService *service) override {
    ++destroyed;
    last_destroyed = service;
  }
};

void testSelectionRegionToggleSnapshotAndObservers() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  const Position p1{5, 5, 7};
  const Position p2{6, 5, 7};
  const Position p3{5, 5, 6};

  map.getOrCreateTile(p1)->setGround(std::make_unique<Item>(100));
  map.getTile(p1)->addItem(std::make_unique<Item>(200));
  map.getOrCreateTile(p2)->setGround(std::make_unique<Item>(100));
  map.getOrCreateTile(p3)->setGround(std::make_unique<Item>(100));

  SelectionService sel;
  CountingObserver obs;
  sel.addObserver(&obs);

  require(sel.isEmpty(), "selection should start empty");

  sel.selectRegion(&map, 5, 5, 6, 5, 7, SelectionFilter::all());
  require(!sel.isEmpty(), "selection should not be empty");
  require(sel.hasSelectionAt(p1) && sel.hasSelectionAt(p2),
          "p1 and p2 should be selected");
  require(!sel.hasSelectionAt(p3), "p3 on floor 6 should not be selected");
  require(sel.getPositions().size() == 2, "expected 2 selected positions");
  require(sel.getUniqueTileCount() == 2, "expected 2 unique tiles");
  require(sel.getEntriesOnFloor(7).size() == 3,
          "expected 3 entities (2 grounds + 1 item)");
  require(sel.getEntriesOnFloor(6).empty(),
          "floor 6 should have 0 selected entities");
  require(obs.changed >= 1, "observer should receive onSelectionChanged");

  // Snapshot & restore must notify observers
  const auto snap = sel.createSnapshot();
  sel.clear();
  require(sel.isEmpty(), "clear should empty selection");
  require(obs.cleared == 1, "observer should receive onSelectionCleared");

  const size_t changed_before_restore = obs.changed;
  sel.restoreSnapshot(snap);
  require(!sel.isEmpty() && sel.getPositions().size() == 2,
          "restoreSnapshot should restore 2 positions");
  require(obs.changed == changed_before_restore + 1,
          "restoreSnapshot(non-empty) must notify observers");

  // Restoring empty snapshot notifies cleared
  sel.restoreSnapshot(MapEditor::Domain::Selection::SelectionSnapshot{});
  require(sel.isEmpty() && obs.cleared == 2,
          "restoreSnapshot(empty) must clear and notify");

  sel.restoreSnapshot(snap);
  sel.deselectAt(p2, SelectionFilter::all());
  require(sel.hasSelectionAt(p1) && !sel.hasSelectionAt(p2),
          "deselectAt(p2) failed");

  const size_t cleared_before = obs.cleared;
  sel.removeObserver(&obs);
  sel.clear();
  require(obs.cleared == cleared_before,
          "removed observer should not be notified");
}

void testPointerFreeEntityIdAndStackIntegrity() {
  const Position p{10, 12, 7};
  const EntityId g_id{p, EntityType::Ground, 0};
  const EntityId i0_id{p, EntityType::Item, 0};
  const EntityId i1_id{p, EntityType::Item, 1};
  const EntityId c_id{p, EntityType::Creature, 0};
  const EntityId s_id{p, EntityType::Spawn, 0};

  require(g_id < i0_id && i0_id < i1_id && i1_id < c_id && c_id < s_id,
          "EntityId ordering mismatch");
  std::unordered_set<EntityId> id_set{g_id, i0_id, i1_id, c_id, s_id};
  require(id_set.size() == 5, "EntityId hashing collision/equality bug");

  const SelectionEntry inv = SelectionEntry::invalid();
  require(!inv.isValid(), "SelectionEntry::invalid() must be invalid");
  require(SelectionEntry::forGround(p, 100).isValid(), "forGround invalid");
  require(SelectionEntry::forItem(p, 3, 200).getStackIndex() == 3,
          "forItem stack_index mismatch");
  require(SelectionEntry::forCreature(p).getType() == EntityType::Creature,
          "forCreature type mismatch");
  require(SelectionEntry::forSpawn(p).getType() == EntityType::Spawn,
          "forSpawn type mismatch");

  // Stack integrity: onTileItemRemoved / onTileItemMoved / onTileItemsCleared
  SelectionService sel;
  sel.addEntity(SelectionEntry::forGround(p, 100));
  sel.addEntity(SelectionEntry::forItem(p, 0, 201));
  sel.addEntity(SelectionEntry::forItem(p, 2, 203));
  sel.addEntity(SelectionEntry::forItem(p, 4, 205));
  sel.addEntity(SelectionEntry::forItem(p, 70, 270)); // overflow > 63
  sel.addEntity(SelectionEntry::forCreature(p));
  sel.addEntity(SelectionEntry::forSpawn(p));

  // Remove index 2: index 0 unchanged, 2 removed, 4 -> 3, 70 -> 69
  sel.onTileItemRemoved(p, 2);
  require(sel.isGroundSelected(p), "ground lost on onTileItemRemoved");
  require(sel.isCreatureSelected(p), "creature lost on onTileItemRemoved");
  require(sel.isSpawnSelected(p), "spawn lost on onTileItemRemoved");
  require(sel.isItemSelected(p, 0), "item 0 should remain selected");
  require(!sel.isItemSelected(p, 2), "removed item 2 should not be selected");
  require(sel.isItemSelected(p, 3) && !sel.isItemSelected(p, 4),
          "item 4 should shift down to 3");
  require(sel.isItemSelected(p, 69) && !sel.isItemSelected(p, 70),
          "overflow item 70 should shift down to 69");

  // Move selected index 3 down to unselected index 1
  sel.onTileItemMoved(p, 3, 1);
  require(sel.isItemSelected(p, 1) && !sel.isItemSelected(p, 3),
          "onTileItemMoved failed for selected->unselected move");

  // Move selected index 0 across overflow boundary to index 69
  // {0, 1, 69} -> {0 (was 1), 68 (was 69), 69 (was 0)}
  sel.onTileItemMoved(p, 0, 69);
  require(sel.isItemSelected(p, 0) && !sel.isItemSelected(p, 1) &&
              sel.isItemSelected(p, 68) && sel.isItemSelected(p, 69),
          "onTileItemMoved failed across overflow boundary");

  // Clear all items at pos while preserving Ground/Creature/Spawn
  sel.onTileItemsCleared(p);
  require(!sel.isItemSelected(p, 0) && !sel.isItemSelected(p, 68) &&
              !sel.isItemSelected(p, 69),
          "onTileItemsCleared did not remove all item selections");
  require(sel.isGroundSelected(p) && sel.isCreatureSelected(p) &&
              sel.isSpawnSelected(p),
          "onTileItemsCleared must preserve ground/creature/spawn");
  require(sel.size() == 3 && sel.getUniqueTileCount() == 1,
          "unexpected count after onTileItemsCleared");
}

void testBatchScopeUniqueTileCountAndChunks() {
  SelectionService sel;
  CountingObserver obs;
  sel.addObserver(&obs);

  const Position a{31, 31, 7}; // chunk (0, 0, 7)
  const Position b{32, 31, 7}; // chunk (1, 0, 7)
  const Position c{32, 32, 6}; // chunk (1, 1, 6)

  {
    SelectionService::BatchScope outer(sel);
    sel.addEntity(SelectionEntry::forGround(a, 100));
    sel.addEntity(SelectionEntry::forItem(a, 0, 200));
    {
      SelectionService::BatchScope inner(sel);
      sel.addEntity(SelectionEntry::forGround(b, 100));
      sel.addEntity(SelectionEntry::forGround(c, 100));
    }
    require(obs.changed == 0,
            "nested BatchScope must not flush before outer scope exits");
  }
  require(obs.changed == 1,
          "outer BatchScope must emit exactly one notification");
  require(sel.size() == 4, "expected 4 selected entities");
  require(sel.getUniqueTileCount() == 3, "expected 3 unique tiles");

  require(sel.hasSelectionInChunk(0, 0, 7), "chunk (0,0,7) should be active");
  require(sel.hasSelectionInChunk(1, 0, 7), "chunk (1,0,7) should be active");
  require(sel.hasSelectionInChunk(1, 1, 6), "chunk (1,1,6) should be active");
  require(!sel.hasSelectionInChunk(0, 1, 7), "chunk (0,1,7) should be empty");
  require(!sel.hasSelectionInChunk(0, 0, 6), "chunk (0,0,6) should be empty");

  // Removing only one of two entities on tile a keeps chunk (0,0,7) active
  sel.removeEntity(EntityId{a, EntityType::Item, 0});
  require(sel.hasSelectionInChunk(0, 0, 7) && sel.getUniqueTileCount() == 3,
          "chunk must stay active while tile still has ground selected");

  // Removing final entity on tile a deactivates chunk (0,0,7)
  sel.removeEntity(EntityId{a, EntityType::Ground, 0});
  require(!sel.hasSelectionInChunk(0, 0, 7) && sel.getUniqueTileCount() == 2,
          "chunk (0,0,7) should clear when last tile entity removed");

  sel.clear();
  require(!sel.hasSelectionInChunk(1, 0, 7) &&
              !sel.hasSelectionInChunk(1, 1, 6) &&
              sel.getUniqueTileCount() == 0,
          "clear must zero all chunk counts and unique tile count");
}

void testBorderIsGround() {
  ItemType ground_type;
  ground_type.server_id = 100;
  ground_type.group = ItemGroup::Ground;

  ItemType border_type;
  border_type.server_id = 150;
  border_type.flags = ItemFlag::AlwaysOnBottom;
  border_type.always_on_top_order = 1;

  ItemType bottom_wall_type;
  bottom_wall_type.server_id = 160;
  bottom_wall_type.flags = ItemFlag::AlwaysOnBottom;
  bottom_wall_type.always_on_top_order = 2;

  ItemType common_type;
  common_type.server_id = 200;

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position p{8, 8, 7};
  auto *tile = map.getOrCreateTile(p);

  auto g = std::make_unique<Item>(100);
  g->setType(&ground_type);
  tile->setGround(std::move(g));

  auto b0 = std::make_unique<Item>(150);
  b0->setType(&border_type);
  tile->addItem(std::move(b0));

  auto w1 = std::make_unique<Item>(160);
  w1->setType(&bottom_wall_type);
  tile->addItem(std::move(w1));

  auto c2 = std::make_unique<Item>(200);
  c2->setType(&common_type);
  tile->addItem(std::move(c2));

  require(SelectionService::isBorderLayerItem(tile->getItem(0)),
          "order-1 AlwaysOnBottom must be recognized as border layer");
  require(!SelectionService::isBorderLayerItem(tile->getItem(1)),
          "order-2 AlwaysOnBottom must NOT be border layer");
  require(!SelectionService::isBorderLayerItem(tile->getItem(2)),
          "common item must NOT be border layer");

  SelectionService sel;
  sel.selectGroundAndBorders(&map, p, true);
  require(sel.isGroundSelected(p) && sel.isItemSelected(p, 0),
          "selectGroundAndBorders must select ground + border");
  require(!sel.isItemSelected(p, 1) && !sel.isItemSelected(p, 2),
          "selectGroundAndBorders must not select wall/common items");

  sel.toggleGroundAndBorders(&map, p);
  require(!sel.isGroundSelected(p) && !sel.isItemSelected(p, 0),
          "toggleGroundAndBorders should deselect ground + border");

  sel.toggleGroundAndBorders(&map, p);
  require(sel.isGroundSelected(p) && sel.isItemSelected(p, 0),
          "second toggleGroundAndBorders should re-select ground + border");

  sel.deselectGroundAndBorders(&map, p);
  require(sel.isEmpty(), "deselectGroundAndBorders should leave empty");
}

void testFloorScopeHelperAndCompensate() {
  // Floor ranges
  const FloorRange r_cur = getFloorRange(SelectionFloorScope::CurrentFloor, 5, true);
  require(r_cur.start_z == 5 && r_cur.end_z == 5, "CurrentFloor range error");
  const FloorRange r_vis_surface = getFloorRange(SelectionFloorScope::VisibleFloors, 5, true);
  require(r_vis_surface.start_z == 7 && r_vis_surface.end_z == 5, "VisibleFloors surface range error");
  const FloorRange r_vis_single = getFloorRange(SelectionFloorScope::VisibleFloors, 5, false);
  require(r_vis_single.start_z == 5 && r_vis_single.end_z == 5, "VisibleFloors with show_all_floors=false must clamp to current");
  const FloorRange r_vis_under = getFloorRange(SelectionFloorScope::VisibleFloors, 9, true, FloorVisibilityMode::ClientVisible);
  require(r_vis_under.start_z == 11 && r_vis_under.end_z == 9, "VisibleFloors ClientVisible underground range error");
  const FloorRange r_vis_all_under = getFloorRange(SelectionFloorScope::VisibleFloors, 9, true, FloorVisibilityMode::AllVisible);
  require(r_vis_all_under.start_z == 15 && r_vis_all_under.end_z == 9, "VisibleFloors AllVisible underground range error");
  const FloorRange r_vis_all_surface = getFloorRange(SelectionFloorScope::VisibleFloors, 5, true, FloorVisibilityMode::AllVisible);
  require(r_vis_all_surface.start_z == 15 && r_vis_all_surface.end_z == 5, "VisibleFloors AllVisible surface range error");
  const FloorRange r_all = getFloorRange(SelectionFloorScope::AllFloors, 5, false);
  require(r_all.start_z == 15 && r_all.end_z == 5, "AllFloors must cover 15..current");

  // 1:1 REDUX Compensate shift math (underground floors always return 0)
  require(getCompensatedFloorShift(5, 7, SelectionFloorScope::VisibleFloors, false) == 0, "compensated=false must return 0");
  require(getCompensatedFloorShift(5, 7, SelectionFloorScope::CurrentFloor, true) == 0, "CurrentFloor shift must be 0");
  require(getCompensatedFloorShift(5, 7, SelectionFloorScope::VisibleFloors, true) == -2, "VisibleFloors shift (5 -> 7) must be -2");
  require(getCompensatedFloorShift(9, 11, SelectionFloorScope::VisibleFloors, true) == 0, "VisibleFloors underground shift (9 -> 11) must be 0 (REDUX)");
  require(getCompensatedFloorShift(5, 9, SelectionFloorScope::AllFloors, true) == -2, "AllFloors shift (5 -> 9) must clamp underground at cur - 7 (-2)");
  require(getCompensatedFloorShift(7, 10, SelectionFloorScope::AllFloors, true) == 0, "AllFloors shift (7 -> 10) must clamp at 0");
  require(getCompensatedFloorShift(8, 10, SelectionFloorScope::AllFloors, true) == 0, "AllFloors underground shift (8 -> 10) must be 0 (REDUX)");

  // Compensated selectBoxRegion + no roof-cover skipping + show_all_floors
  ChunkedMap map;
  map.createNew(64, 64, 1098);

  ItemType opaque_ground;
  opaque_ground.server_id = 100;
  opaque_ground.group = ItemGroup::Ground;

  auto putGround = [&](const Position &pos) {
    auto g = std::make_unique<Item>(100);
    g->setType(&opaque_ground);
    map.getOrCreateTile(pos)->setGround(std::move(g));
  };

  // Floor 7 tile at (8, 8, 7) aligns visually with (10, 10, 5)
  putGround({8, 8, 7});
  // Floor 7 tile at (12, 8, 7) aligns visually with (14, 10, 5), under roof at (13, 9, 6)
  putGround({12, 8, 7});
  putGround({13, 9, 6});
  Creature cr;
  cr.name = "Demon";
  map.getTile({8, 8, 7})->setCreature(std::make_unique<Creature>(cr));
  Spawn sp;
  sp.radius = 2;
  map.getTile({8, 8, 7})->setSpawn(std::make_unique<Spawn>(sp));

  SelectionSettings settings;
  settings.floor_scope = SelectionFloorScope::VisibleFloors;
  settings.compensated = true;

  ViewSettings view;
  view.show_all_floors = true;
  view.show_creatures = false;
  view.show_spawns = false;

  SelectionService sel;
  selectBoxRegion(&map, sel, 10, 10, 14, 10, 5, &settings,
                  SelectionOperationMode::Replace, &view, nullptr);
  require(sel.isGroundSelected({8, 8, 7}),
          "compensated VisibleFloors box must select (8,8,7)");
  require(!sel.isCreatureSelected({8, 8, 7}) && !sel.isSpawnSelected({8, 8, 7}),
          "selectBoxRegion must honor show_creatures/show_spawns=false");
  require(sel.isGroundSelected({13, 9, 6}),
          "compensated VisibleFloors box must select roof (13,9,6)");
  require(sel.isGroundSelected({12, 8, 7}),
          "REDUX VisibleFloors box must include lower tile (12,8,7) under roof");

  // show_all_floors=false restricts VisibleFloors to current_floor only
  view.show_all_floors = false;
  selectBoxRegion(&map, sel, 10, 10, 14, 10, 5, &settings,
                  SelectionOperationMode::Replace, &view, nullptr);
  require(sel.isEmpty(),
          "show_all_floors=false must not select lower floor tiles");

  // selectTileStackAcrossFloors + hasSelectionInTileStack
  view.show_all_floors = true;
  view.show_creatures = true;
  selectTileStackAcrossFloors(&map, sel, {10, 10, 5},
                              SelectionFloorScope::VisibleFloors,
                              SelectionOperationMode::Add, true, true, &view,
                              nullptr);
  require(hasSelectionInTileStack(&map, sel, {10, 10, 5},
                                  SelectionFloorScope::VisibleFloors, true,
                                  true, nullptr),
          "hasSelectionInTileStack should detect selected (8,8,7)");
  require(sel.isCreatureSelected({8, 8, 7}),
          "selectTileStackAcrossFloors should include creature when visible");
}

void testBoundary64BatchDeltasAndRegistryEpoch() {
  const Position p{4, 4, 7};
  SelectionService sel;
  // Exact 64 -> 63 bitmask/overflow boundary + non-Item stack_index normalization
  sel.addEntity(SelectionEntry::forItem(p, 63, 263));
  sel.addEntity(SelectionEntry::forItem(p, 64, 264));
  sel.onTileItemRemoved(p, 0);
  require(sel.isItemSelected(p, 62) && sel.isItemSelected(p, 63) && !sel.isItemSelected(p, 64),
          "onTileItemRemoved 64->63 boundary failed");
  sel.onTileItemMoved(p, 63, 64);
  require(sel.isItemSelected(p, 62) && !sel.isItemSelected(p, 63) &&
              sel.isItemSelected(p, 64),
          "onTileItemMoved 63->64 boundary failed");
  sel.onTileItemMoved(p, 64, 62);
  require(sel.isItemSelected(p, 62) && sel.isItemSelected(p, 63) &&
              !sel.isItemSelected(p, 64),
          "onTileItemMoved 64->62 boundary failed");
  sel.clear();
  sel.addEntity(SelectionEntry{EntityId{p, EntityType::Ground, 7}, 100});
  require(sel.isGroundSelected(p) && sel.isSelected(EntityId{p, EntityType::Ground, 0}) && sel.size() == 1,
          "SelectionBucket must normalize non-Item stack_index to 0");
  sel.removeEntity(EntityId{p, EntityType::Ground, 9});
  require(sel.isEmpty(), "SelectionBucket remove must normalize non-Item stack_index");

  // BatchScope delta accuracy (#85-13)
  CountingObserver obs;
  sel.addObserver(&obs);
  const auto eA = SelectionEntry::forGround({1, 1, 7}, 100);
  const auto eB = SelectionEntry::forGround({2, 1, 7}, 100);
  const auto eC = SelectionEntry::forGround({3, 1, 7}, 100);
  sel.addEntity(eA);
  { SelectionService::BatchScope b(sel); sel.addEntity(eB); sel.clear(); sel.addEntity(eC); }
  require(obs.last_added.size() == 1 && obs.last_added[0].id == eC.id &&
          obs.last_removed.size() == 1 && obs.last_removed[0].id == eA.id,
          "clear() in BatchScope must cancel same-batch add B");
  sel.clear(); sel.addEntity(eA);
  { SelectionService::BatchScope b(sel); sel.restoreSnapshot({}); sel.addEntity(eC); }
  require(obs.last_added.size() == 1 && obs.last_added[0].id == eC.id &&
          obs.last_removed.size() == 1 && obs.last_removed[0].id == eA.id,
          "restoreSnapshot(empty) in BatchScope must retain A in removed");
  sel.removeObserver(&obs);

  // BrushRegistry WallBrush overwrite redirect-cache safety & case-insensitive overwrite (#85-1, #85-4)
  MapEditor::Brushes::BrushRegistry reg;
  auto old_stone = std::make_unique<MapEditor::Brushes::WallBrush>("Stone", 100, reg);
  const auto *old_stone_ptr = old_stone.get();
  reg.addBrush(std::move(old_stone));
  const auto old_id = reg.getBrushId(old_stone_ptr);
  auto trim = std::make_unique<MapEditor::Brushes::WallBrush>("Trim", 101, reg);
  trim->addRedirectName("Stone");
  const auto *trim_ptr = trim.get();
  reg.addBrush(std::move(trim));
  require(trim_ptr->getRedirectBrushes().size() == 1 && trim_ptr->getRedirectBrushes()[0] == old_stone_ptr,
          "initial redirect target mismatch");
  const uint64_t ep_before = reg.getMutationEpoch();
  auto new_stone = std::make_unique<MapEditor::Brushes::WallBrush>("stone", 102, reg);
  const auto *new_stone_ptr = new_stone.get();
  reg.addBrush(std::move(new_stone));
  require(reg.getMutationEpoch() > ep_before, "addBrush must bump mutation epoch");
  const auto new_id = reg.getBrushId(new_stone_ptr);
  require(new_id > old_id && reg.getBrushById(old_id) == nullptr &&
          reg.getBrushById(new_id) == new_stone_ptr &&
          reg.getBrush("STONE") == new_stone_ptr,
          "case-insensitive overwrite must allocate monotonic BrushId and invalidate old ID");
  const auto &redir = trim_ptr->getRedirectBrushes();
  require(redir.size() == 1 && redir[0] == new_stone_ptr, "redirect cache must refresh after overwrite");
  const uint64_t ep_clear = reg.getMutationEpoch();
  reg.clear();
  require(reg.getMutationEpoch() > ep_clear, "clear must bump mutation epoch");
}

void testObserverLifetimeAndMapTabCloseOrder() {
  // 1) Raw observer receives onSelectionServiceDestroyed() cleanly, including
  // when a sibling observer defensively calls removeObserver() during teardown.
  CountingObserver obs;
  struct ReentrantObserver final : ISelectionObserver {
    SelectionService *service = nullptr;
    size_t destroyed = 0;
    void onSelectionChanged(const std::vector<SelectionEntry> &,
                            const std::vector<SelectionEntry> &) override {}
    void onSelectionCleared() override {}
    void onSelectionServiceDestroyed(const SelectionService *svc) override {
      ++destroyed;
      if (service && service == svc) {
        service->removeObserver(this);
      }
    }
  } reentrant;

  const SelectionService *dead_ptr = nullptr;
  {
    SelectionService transient;
    dead_ptr = &transient;
    reentrant.service = &transient;
    transient.addObserver(&reentrant);
    transient.addObserver(&obs);
  }
  require(reentrant.destroyed == 1 && obs.destroyed == 1 &&
              obs.last_destroyed == dead_ptr,
          "SelectionService destructor must notify all registered observers safely");

  // 2) ScopedSelectionObserver auto-detaches if SelectionService dies first,
  // rebinds cleanly to a live service, and detaches on its own destruction.
  CountingObserver target;
  ScopedSelectionObserver scoped(&target);
  const SelectionService *first_ptr = nullptr;
  {
    SelectionService first;
    first_ptr = &first;
    scoped.reset(&first);
    require(scoped.isBound() && scoped.getService() == &first,
            "ScopedSelectionObserver must track bound service");
    first.addEntity(SelectionEntry::forGround({1, 1, 7}, 100));
    require(target.changed == 1,
            "ScopedSelectionObserver must forward onSelectionChanged");
  }
  require(!scoped.isBound() && scoped.getService() == nullptr &&
              target.destroyed == 1 && target.last_destroyed == first_ptr,
          "ScopedSelectionObserver must auto-detach when SelectionService dies");

  SelectionService second;
  scoped.reset(&second);
  second.addEntity(SelectionEntry::forGround({2, 2, 7}, 100));
  require(target.changed == 2 && scoped.getService() == &second,
          "ScopedSelectionObserver must rebind cleanly after prior service died");
  scoped.reset(nullptr);
  second.clear();
  require(target.cleared == 0 && !scoped.isBound(),
          "ScopedSelectionObserver::reset(nullptr) must detach cleanly");

  // 3) OverlayManager auto-detaches if its bound SelectionService is destroyed
  // before bindSession(nullptr) or ~OverlayManager() is invoked.
  MapEditor::Presentation::OverlayManager overlay_mgr;
  {
    auto dying = std::make_unique<SelectionService>();
    overlay_mgr.bindSession({.selectionService = dying.get()});
    require(overlay_mgr.getBoundSelectionService() == dying.get(),
            "OverlayManager must bind selection service");
  }
  require(overlay_mgr.getBoundSelectionService() == nullptr,
          "OverlayManager must auto-detach when bound SelectionService dies");
  overlay_mgr.bindSession({.selectionService = &second});
  require(overlay_mgr.getBoundSelectionService() == &second,
          "OverlayManager must rebind after prior SelectionService destruction");
  overlay_mgr.bindSession({.selectionService = nullptr});
  require(overlay_mgr.getBoundSelectionService() == nullptr,
          "OverlayManager must unbind cleanly on null session");

  // 4) Production tab-close lifecycle (SessionLifecycleManager::requestCloseTab
  // -> extractDeferredSessions -> destroyPendingSessions) must keep the closing
  // session alive during on_tab_changed_ so observers can unbind cleanly before
  // deferred destruction.
  MapEditor::AppLogic::MapTabManager tabs;
  MapEditor::AppLogic::SessionLifecycleManager lifecycle;
  MapEditor::Rendering::RenderingManager rendering_manager;
  auto openTestTab = [&tabs]() {
    auto map = std::make_unique<ChunkedMap>();
    map->createNew(16, 16, 1098);
    tabs.openMap(std::move(map));
  };
  openTestTab();
  openTestTab();
  require(tabs.getActiveTabIndex() == 1, "Second tab must be active");

  SelectionService *closing_sel =
      &tabs.getActiveSession()->getSelectionService();
  CountingObserver tab_obs;
  closing_sel->addObserver(&tab_obs);
  overlay_mgr.bindSession({.selectionService = closing_sel});

  bool alive_during_cb = false;
  SelectionService *rebound_sel = nullptr;
  tabs.setTabChangedCallback([&](int /*old_index*/, int new_index) {
    alive_during_cb = (tab_obs.destroyed == 0);
    closing_sel->removeObserver(&tab_obs);
    auto *next = tabs.getSession(new_index);
    rebound_sel = next ? &next->getSelectionService() : nullptr;
    overlay_mgr.bindSession({.selectionService = rebound_sel});
  });

  lifecycle.requestCloseTab(1);
  require(lifecycle.extractDeferredSessions(tabs),
          "extractDeferredSessions must extract tab 1");
  require(alive_during_cb,
          "extractSession() must keep closing session alive during on_tab_changed_");
  require(lifecycle.hasPendingDestruction() && tab_obs.destroyed == 0 &&
              rebound_sel != nullptr && tabs.getActiveTabIndex() == 0,
          "Closing active tab must defer destruction and rebind to remaining tab");
  lifecycle.destroyPendingSessions(rendering_manager);
  require(!lifecycle.hasPendingDestruction() && tab_obs.destroyed == 0,
          "Removed observer must not receive destroy notification on deferred destroy");

  CountingObserver lingering_obs;
  rebound_sel->addObserver(&lingering_obs);
  bool last_alive_during_cb = false;
  int last_new_index = 99;
  tabs.setTabChangedCallback([&](int /*old_index*/, int new_index) {
    last_alive_during_cb = (lingering_obs.destroyed == 0);
    last_new_index = new_index;
    overlay_mgr.bindSession({.selectionService = nullptr});
  });

  lifecycle.requestCloseTab(0);
  require(lifecycle.extractDeferredSessions(tabs),
          "extractDeferredSessions must extract final tab 0");
  require(last_alive_during_cb && last_new_index == -1 &&
              tabs.getTabCount() == 0 && lingering_obs.destroyed == 0,
          "Closing final tab must fire on_tab_changed_(-1, -1) while session stays alive");
  lifecycle.destroyPendingSessions(rendering_manager);
  require(lingering_obs.destroyed == 1 &&
              lingering_obs.last_destroyed == rebound_sel,
          "destroyPendingSessions must destroy final session and notify observers");
}

} // namespace

int main() {
  try {
    testSelectionRegionToggleSnapshotAndObservers();
    testPointerFreeEntityIdAndStackIntegrity();
    testBatchScopeUniqueTileCountAndChunks();
    testBorderIsGround();
    testFloorScopeHelperAndCompensate();
    testBoundary64BatchDeltasAndRegistryEpoch();
    testObserverLifetimeAndMapTabCloseOrder();
    std::cout << "SelectionServiceTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SelectionServiceTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
