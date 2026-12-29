#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <imgui.h>

#include "Controllers/SearchController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CopyBuffer.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/SearchTargetPulseOverlay.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Search/SearchResultLiveTracker.h"
#include "Services/Search/SearchResultProjector.h"
#include "Services/Search/SearchSelectionOps.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Utils/HighlightPalette.h"
#include "Tests/SearchTestFixtures.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Map/MapContextMenuHelpers.h"

namespace SearchLiveTrackingTests {

using namespace SearchTests;
using MapEditor::Domain::CopyBuffer;
using MapEditor::Domain::History::ActionType;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Domain::ICoordinateTransformer;
using MapEditor::Domain::Search::MissingGroundReason;
using MapEditor::Domain::Search::SearchCanvasPulseTarget;
using MapEditor::Domain::Selection::SelectionEntry;
using MapEditor::Presentation::SearchTargetPulseOverlay;
using MapEditor::Services::ClipboardService;
using MapEditor::Services::MapEditingService;
using MapEditor::Services::SpriteManager;
using MapEditor::Services::ViewSettings;
using MapEditor::Services::Search::canClearEntryProperties;
using MapEditor::Services::Search::SearchResultLiveTracker;
using MapEditor::Services::Search::SearchResultProjector;
using MapEditor::Services::Selection::SelectionService;

class TestCamera final : public ICoordinateTransformer {
public:
  float zoom = 2.34375f;
  int floor = 7;

  glm::vec2 tileToScreen(const Position &pos) const override {
    return glm::vec2(100.0f + static_cast<float>(pos.x) * 32.0f * zoom,
                     100.0f + static_cast<float>(pos.y) * 32.0f * zoom);
  }
  Position screenToTile(const glm::vec2 &screenPos) const override {
    const int32_t tx =
        static_cast<int32_t>(std::floor((screenPos.x - 100.0f) / (32.0f * zoom)));
    const int32_t ty =
        static_cast<int32_t>(std::floor((screenPos.y - 100.0f) / (32.0f * zoom)));
    return Position{tx, ty, static_cast<int16_t>(floor)};
  }
  glm::vec2 getViewportPos() const override { return {0.0f, 0.0f}; }
  glm::vec2 getViewportSize() const override { return {1280.0f, 720.0f}; }
  glm::vec2 getCameraPosition() const override { return {10.0f, 10.0f}; }
  float getZoom() const override { return zoom; }
  int getCurrentFloor() const override { return floor; }
};

inline void testMoveUndoRedoAndLiveTracking() {
  ClientDataService cd;
  populateMapTestClientData(cd);
  const auto &store = cd.getItemDefinitionStore();

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager history;
  SelectionService selection;
  MapEditingService editor;
  SearchResultLiveTracker tracker;

  const Position p_sword_a{4, 4, 7};
  const Position p_sword_b{6, 4, 7};
  const Position p_bag_a{4, 6, 7};
  const Position p_bag_b{5, 6, 7};
  const Position p_cr_a{4, 8, 7};
  const Position p_cr_b{7, 8, 7};

  setTileGround(map, cd, p_sword_a, kGroundId);
  setTileGround(map, cd, p_sword_b, kGroundId);
  setTileGround(map, cd, p_bag_a, kGroundId);
  setTileGround(map, cd, p_bag_b, kGroundId);
  setTileGround(map, cd, p_cr_a, kGroundId);
  setTileGround(map, cd, p_cr_b, kGroundId);

  Item *sword = addTileItem(map, cd, p_sword_a, kPickupItemId);
  sword->setActionId(4100);
  const uint64_t sword_id = sword->getInstanceId();

  auto bag_up = makeTypedItem(cd, kBackpackId);
  auto inner_sword = makeTypedItem(cd, kPickupItemId);
  inner_sword->setUniqueId(5200);
  bag_up->addContainerItem(std::move(inner_sword));
  map.getTile(p_bag_a)->addItemDirect(std::move(bag_up));
  const uint64_t bag_id = map.getTile(p_bag_a)->getItem(0)->getInstanceId();
  const uint64_t nested_id =
      map.getTile(p_bag_a)->getItem(0)->getContainerItems()[0]->getInstanceId();

  Creature *cr = setTileCreature(map, p_cr_a, "Demon", false, 60, 2,
                                 Outfit{.lookType = 35});
  const uint64_t cr_id = cr->getInstanceId();
  require(sword_id != 0u && bag_id != 0u && nested_id != 0u && cr_id != 0u,
          "all placed entities must have non-zero map-assigned instance_ids");

  SearchSessionState state;
  SearchResultGroup g_sword{.item_id = kPickupItemId, .title = "brass key", .expanded = true};
  g_sword.entries.push_back({.position = p_sword_a,
                             .kind = SearchResultKind::Pickupable,
                             .item_id = kPickupItemId,
                             .entity_instance_id = sword_id,
                             .action_id = 4100});
  g_sword.entries.push_back({.position = p_bag_a,
                             .kind = SearchResultKind::UniqueId,
                             .item_id = kPickupItemId,
                             .entity_instance_id = nested_id,
                             .unique_id = 5200,
                             .is_in_container = true,
                             .parent_container_name = "backpack"});
  SearchResultGroup g_bag{.item_id = kBackpackId, .title = "backpack", .expanded = true};
  g_bag.entries.push_back({.position = p_bag_a,
                           .kind = SearchResultKind::Container,
                           .item_id = kBackpackId,
                           .entity_instance_id = bag_id,
                           .container_items = {{.item_id = kPickupItemId, .count = 1}}});
  SearchResultGroup g_cr{.key_kind = GroupKeyKind::CreatureName,
                         .title = "Demon",
                         .creature_name = "Demon",
                         .expanded = true};
  g_cr.entries.push_back({.position = p_cr_a,
                          .kind = SearchResultKind::Creature,
                          .item_id = 35,
                          .entity_instance_id = cr_id,
                          .creature_name = "Demon"});
  state.applyResults({g_sword, g_bag, g_cr}, 1u);
  state.armCanvasPulse(p_sword_a, sword_id, kPickupItemId, SearchResultKind::Pickupable);
  const uint64_t initial_results_ver = state.results_version;
  const uint64_t initial_pulse_epoch = state.canvasPulse().epoch;

  // 1. Move Spike Sword A -> B via MapEditingService::moveItems
  selection.addEntity(SelectionEntry::forItem(p_sword_a, 0u, kPickupItemId));
  std::vector<Position> affected;
  MapEditingService::MoveOptions opts{};
  opts.out_affected_tiles = &affected;
  require(editor.moveItems(&map, selection, history, 2, 0, 0, opts),
          "moveItems must move Spike Sword from A to B");
  require(map.getTile(p_sword_b)->getItem(0)->getInstanceId() == sword_id,
          "moving an item across tiles must preserve its entity_instance_id");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, affected),
          "live tracker must report change on item move");
  require(state.groups[0].entries[0].position == p_sword_b &&
              !state.groups[0].entries[0].is_removed &&
              state.results_version == initial_results_ver &&
              state.live_revision == 1u,
          "item move must update position & live_revision without resetting results_version");
  require(state.canvasPulse().active &&
              state.canvasPulse().position == p_sword_b &&
              state.canvasPulse().epoch == initial_pulse_epoch,
          "active canvas pulse must follow moved item without restarting pulse epoch");

  // 2. Undo move -> Spike Sword returns to A with preserved instance_id & pulse follows
  std::vector<Position> undo_affected;
  require(!history.undo(&map, &store, &selection, &undo_affected).empty(),
          "undo moveItems must succeed");
  require(map.getTile(p_sword_a)->getItem(0)->getInstanceId() == sword_id,
          "undo must preserve item entity_instance_id via TileSnapshot");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, undo_affected),
          "live tracker must reconcile undo move");
  require(state.groups[0].entries[0].position == p_sword_a &&
              state.canvasPulse().active &&
              state.canvasPulse().position == p_sword_a,
          "undo move must move entry and pulse back to A");

  // 3. Redo move -> returns to B cleanly
  std::vector<Position> redo_affected;
  require(!history.redo(&map, &store, &selection, &redo_affected).empty(),
          "redo moveItems must succeed");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, redo_affected),
          "live tracker must reconcile redo move");
  require(state.groups[0].entries[0].position == p_sword_b &&
              state.canvasPulse().position == p_sword_b,
          "redo move must move entry and pulse back to B");

  // 4. Move container with nested item -> BOTH container and nested child follow!
  selection.clear();
  selection.addEntity(SelectionEntry::forItem(p_bag_a, 0u, kBackpackId));
  affected.clear();
  require(editor.moveItems(&map, selection, history, 1, 0, 0, opts),
          "moveItems must move backpack with nested child");
  require(map.getTile(p_bag_b)->getItem(0)->getInstanceId() == bag_id &&
              map.getTile(p_bag_b)->getItem(0)->getContainerItems()[0]->getInstanceId() ==
                  nested_id,
          "moving a container must preserve both parent and nested child instance_ids");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, affected),
          "live tracker must update moved container and nested child");
  require(state.groups[1].entries[0].position == p_bag_b &&
              state.groups[0].entries[1].position == p_bag_b,
          "container and nested child search entries must both update to p_bag_b");

  // 5. Move creature -> preserves instance_id & updates entry position
  selection.clear();
  selection.addEntity(SelectionEntry::forCreature(p_cr_a));
  affected.clear();
  require(editor.moveItems(&map, selection, history, 3, 0, 0, opts),
          "moveItems must move creature");
  require(map.getTile(p_cr_b)->getCreature()->getInstanceId() == cr_id,
          "moving creature must preserve entity_instance_id");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, affected),
          "live tracker must update moved creature");
  require(state.groups[2].entries[0].position == p_cr_b,
          "creature search entry must update to p_cr_b");

  // 6. Delete Spike Sword -> marks is_removed, dismisses pulse, disables clear; Undo resurrects!
  history.beginOperation("Delete sword", ActionType::Delete);
  history.recordTileBefore(p_sword_b, map.getTile(p_sword_b));
  map.getTile(p_sword_b)->removeItem(0u);
  history.endOperation(&map);
  const std::vector<Position> del_pos{p_sword_b};
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, del_pos),
          "live tracker must mark deleted item removed");
  require(state.groups[0].entries[0].is_removed &&
              !canClearEntryProperties(state.groups[0].entries[0]) &&
              !state.canvasPulse().active,
          "deleted item must set is_removed, block clear, and dismiss canvas pulse");

  // Verify SearchResultProjector reacts to live_revision and matches "removed" filter
  SearchResultProjector projector;
  state.live_filter = "removed";
  projector.project(state, &store);
  require(projector.metrics().filtered_matches == 1u,
          "live filter 'removed' must surface the single removed entry");

  // Undo deletion -> resurrects entry with exact same instance_id
  undo_affected.clear();
  require(!history.undo(&map, &store, nullptr, &undo_affected).empty(),
          "undo deletion must succeed");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, undo_affected),
          "live tracker must resurrect entry on undo deletion");
  require(!state.groups[0].entries[0].is_removed &&
              canClearEntryProperties(state.groups[0].entries[0]),
          "undo deletion must clear is_removed and re-enable clearable actions");
  projector.project(state, &store);
  require(projector.metrics().filtered_matches == 0u,
          "projector must re-project on live_revision bump when entry is resurrected");

  // 7. In-place property mutation live-updates metadata on entry
  Item *live_sword = map.getTile(p_sword_b)->getItem(0);
  live_sword->setActionId(0);
  live_sword->setUniqueId(7777);
  live_sword->setText("Sword of Fury");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, del_pos),
          "live tracker must refresh modified item properties");
  require(state.groups[0].entries[0].action_id == 0 &&
              state.groups[0].entries[0].unique_id == 7777 &&
              state.groups[0].entries[0].text == "Sword of Fury",
          "entry AID/UID/text must mirror live item properties");
}

inline void testMissingGroundLiveTracking() {
  ClientDataService cd;
  populateMapTestClientData(cd);
  const auto &store = cd.getItemDefinitionStore();

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager history;
  SearchResultLiveTracker tracker;

  const Position p_empty{12, 12, 7};
  const Position p_spawn{14, 12, 7};
  Spawn *sp = setTileSpawn(map, p_spawn, 2);
  const uint64_t spawn_id = sp->getInstanceId();

  SearchSessionState state;
  SearchResultGroup g_empty{.key_kind = GroupKeyKind::MissingGroundEmpty,
                            .title = "Empty Tiles",
                            .expanded = true};
  g_empty.entries.push_back({.position = p_empty,
                             .kind = SearchResultKind::MissingGround,
                             .entity_instance_id = 0u});
  SearchResultGroup g_spawn{.key_kind = GroupKeyKind::MissingGroundSpawns,
                            .title = "Spawns",
                            .expanded = true};
  g_spawn.entries.push_back({.position = p_spawn,
                             .kind = SearchResultKind::MissingGround,
                             .entity_instance_id = spawn_id});
  state.applyResults({g_empty, g_spawn}, 1u);
  state.armCanvasPulse(p_empty, 0u, 0u, SearchResultKind::MissingGround);

  // Fixing empty MissingGround by placing ground marks it removed and dismisses pulse
  history.beginOperation("Place ground", ActionType::Draw);
  history.recordTileBefore(p_empty, map.getTile(p_empty));
  setTileGround(map, cd, p_empty, kGroundId);
  history.endOperation(&map);
  const std::vector<Position> fixed_pos{p_empty};
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, fixed_pos),
          "placing ground on MissingGround must update entry");
  require(state.groups[0].entries[0].is_removed && !state.canvasPulse().active,
          "fixed MissingGround entry must be marked removed and dismiss pulse");

  // Undoing ground placement resurrects the MissingGround entry
  std::vector<Position> undo_pos;
  require(!history.undo(&map, &store, nullptr, &undo_pos).empty(),
          "undo ground placement must succeed");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, undo_pos),
          "undo ground placement must resurrect MissingGround entry");
  require(!state.groups[0].entries[0].is_removed,
          "MissingGround entry must clear is_removed when ground is undone");

  // Spawn MissingGround: placing ground fixes it; Undo resurrects; deleting spawn resolves it
  state.armCanvasPulse(p_spawn, spawn_id, 0u, SearchResultKind::MissingGround);
  history.beginOperation("Fix spawn ground", ActionType::Draw);
  history.recordTileBefore(p_spawn, map.getTile(p_spawn));
  setTileGround(map, cd, p_spawn, kGroundId);
  history.endOperation(&map);
  const std::vector<Position> spawn_pos{p_spawn};
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, spawn_pos),
          "placing ground under ungrounded spawn must reconcile entry");
  require(state.groups[1].entries[0].is_removed && !state.canvasPulse().active,
          "fixing spawn MissingGround must mark removed and dismiss pulse");

  undo_pos.clear();
  require(!history.undo(&map, &store, nullptr, &undo_pos).empty(),
          "undo spawn ground fix must succeed");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, undo_pos) &&
              !state.groups[1].entries[0].is_removed,
          "undoing spawn ground fix must resurrect spawn MissingGround entry");

  map.getTile(p_spawn)->removeSpawn();
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, spawn_pos) &&
              state.groups[1].entries[0].is_removed,
          "deleting ungrounded spawn must mark its MissingGround entry removed");

  // Item MissingGround with another item remaining vs sole item moved to grounded tile
  const Position p_multi{16, 12, 7};
  const Position p_solo{18, 12, 7};
  const Position p_grounded{20, 12, 7};
  setTileGround(map, cd, p_grounded, kGroundId);
  Item *m1 = addTileItem(map, cd, p_multi, kPickupItemId);
  (void)addTileItem(map, cd, p_multi, kPlainItemId);
  Item *solo = addTileItem(map, cd, p_solo, kPickupItemId);
  const uint64_t m1_id = m1->getInstanceId();
  const uint64_t solo_id = solo->getInstanceId();

  SearchResultGroup g_item{.item_id = kPickupItemId, .title = "brass key", .expanded = true};
  g_item.entries.push_back({.position = p_multi,
                            .kind = SearchResultKind::MissingGround,
                            .item_id = kPickupItemId,
                            .entity_instance_id = m1_id,
                            .missing_ground_reason = MissingGroundReason::MaskedByCarpetOrContent});
  g_item.entries.push_back({.position = p_solo,
                            .kind = SearchResultKind::MissingGround,
                            .item_id = kPickupItemId,
                            .entity_instance_id = solo_id,
                            .missing_ground_reason = MissingGroundReason::MaskedByCarpetOrContent});
  state.applyResults({g_item}, 2u);
  state.armCanvasPulse(p_multi, m1_id, kPickupItemId, SearchResultKind::MissingGround);

  // Move m1 from p_multi -> p_grounded while second item remains ungrounded on p_multi
  SelectionService selection;
  MapEditingService editor;
  selection.addEntity(SelectionEntry::forItem(p_multi, 0u, kPickupItemId));
  std::vector<Position> moved_pos;
  MapEditingService::MoveOptions opts{};
  opts.out_affected_tiles = &moved_pos;
  require(editor.moveItems(&map, selection, history, 4, 0, 0, opts),
          "moveItems must move m1 from p_multi to p_grounded");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, moved_pos),
          "reconcile must dismiss pulse when MissingGround representative leaves");
  require(state.groups[0].entries[0].position == p_multi &&
              !state.groups[0].entries[0].is_removed &&
              !state.canvasPulse().active,
          "MissingGround entry must stay on p_multi (still ungrounded) and dismiss pulse");

  // Move solo item off p_solo -> p_grounded: p_solo is now empty -> resolved at p_solo
  selection.clear();
  selection.addEntity(SelectionEntry::forItem(p_solo, 0u, kPickupItemId));
  moved_pos.clear();
  require(editor.moveItems(&map, selection, history, 2, 0, 0, opts),
          "moveItems must move solo item from p_solo to p_grounded");
  require(tracker.reconcileMutatedTiles(state, map, &store, &cd, moved_pos),
          "reconcile must update cleared solo MissingGround tile");
  require(state.groups[0].entries[1].position == p_solo &&
              state.groups[0].entries[1].is_removed,
          "cleared solo MissingGround must remain at p_solo and mark removed");
}

inline void testCopyPasteAndDeleteRecreateAbaSafety() {
  ClientDataService cd;
  populateMapTestClientData(cd);
  const auto &store = cd.getItemDefinitionStore();

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager history;
  SelectionService selection;
  SearchResultLiveTracker tracker;

  const Position p_src{6, 6, 7};
  const Position p_clone{8, 6, 7};
  const Position p_paste{10, 6, 7};

  setTileGround(map, cd, p_src, kGroundId);
  auto bp = makeTypedItem(cd, kBackpackId);
  bp->addContainerItem(makeTypedItem(cd, kPickupItemId));
  map.getTile(p_src)->addItemDirect(std::move(bp));
  Creature *src_cr =
      setTileCreature(map, p_src, "Orc", false, 60, 2, Outfit{.lookType = 5});
  Spawn *src_sp = setTileSpawn(map, p_src, 3);

  const uint64_t src_ground_id = map.getTile(p_src)->getGround()->getInstanceId();
  const uint64_t src_bp_id = map.getTile(p_src)->getItem(0)->getInstanceId();
  const uint64_t src_nested_id =
      map.getTile(p_src)->getItem(0)->getContainerItems()[0]->getInstanceId();
  const uint64_t src_cr_id = src_cr->getInstanceId();
  const uint64_t src_sp_id = src_sp->getInstanceId();

  // 1. Direct copy / copy-assign on Item, Creature, Spawn must NEVER preserve instance_id
  const Item &src_ground_ref = *map.getTile(p_src)->getGround();
  auto cloned_ground = src_ground_ref.clone();
  Item assigned_ground;
  assigned_ground.setInstanceId(0xDEAD'0000'0000'0001ULL);
  assigned_ground = src_ground_ref;
  Creature copied_cr(*src_cr);
  Creature assigned_cr;
  assigned_cr.setInstanceId(0xDEAD'0000'0000'0002ULL);
  assigned_cr = *src_cr;
  Spawn copied_sp(*src_sp);
  Spawn assigned_sp;
  assigned_sp.setInstanceId(0xDEAD'0000'0000'0003ULL);
  assigned_sp = *src_sp;
  require(cloned_ground->getInstanceId() == 0u &&
              assigned_ground.getInstanceId() == 0u &&
              copied_cr.getInstanceId() == 0u &&
              assigned_cr.getInstanceId() == 0u &&
              copied_sp.getInstanceId() == 0u &&
              assigned_sp.getInstanceId() == 0u,
          "copy construction and copy assignment must zero entity instance_ids");

  // 2. Tile::clone() + map.setTile() must stamp fresh non-duplicate IDs
  auto cloned_tile = map.getTile(p_src)->clone();
  cloned_tile->setPosition(p_clone);
  map.setTile(p_clone, std::move(cloned_tile));
  const Tile *t_clone = map.getTile(p_clone);
  require(t_clone != nullptr &&
              t_clone->getGround()->getInstanceId() != 0u &&
              t_clone->getGround()->getInstanceId() != src_ground_id &&
              t_clone->getItem(0)->getInstanceId() != src_bp_id &&
              t_clone->getItem(0)->getContainerItems()[0]->getInstanceId() !=
                  src_nested_id &&
              t_clone->getCreature()->getInstanceId() != src_cr_id &&
              t_clone->getSpawn()->getInstanceId() != src_sp_id,
          "Tile::clone() attached to map must allocate fresh non-duplicate IDs");

  // 3. Clipboard copy + paste must allocate fresh non-duplicate IDs for all entity types
  selection.selectTile(&map, p_src);
  CopyBuffer copy_buffer;
  ClipboardService clipboard(copy_buffer);
  require(clipboard.copy(&map, selection) == 1u,
          "ClipboardService::copy must copy source tile");
  require(ClipboardService::commitTiles(copy_buffer.getTiles(), &map,
                                        &selection, &history, p_paste) == 1u,
          "ClipboardService::commitTiles must paste onto destination tile");
  const Tile *t_paste = map.getTile(p_paste);
  require(t_paste != nullptr && t_paste->getGround() != nullptr &&
              t_paste->getItem(0) != nullptr &&
              t_paste->getCreature() != nullptr &&
              t_paste->getSpawn() != nullptr,
          "pasted tile must contain ground, container, creature, and spawn");
  require(t_paste->getGround()->getInstanceId() != src_ground_id &&
              t_paste->getItem(0)->getInstanceId() != src_bp_id &&
              t_paste->getItem(0)->getContainerItems()[0]->getInstanceId() !=
                  src_nested_id &&
              t_paste->getCreature()->getInstanceId() != src_cr_id &&
              t_paste->getSpawn()->getInstanceId() != src_sp_id &&
              (t_paste->getCreature()->getInstanceId() >> 32) != 0u &&
              (t_paste->getSpawn()->getInstanceId() >> 32) != 0u,
          "Clipboard copy/paste must never duplicate entity instance_ids");

  // 4. Moving an item from a detached Tile (epoch 0) onto a live map tile re-stamps it
  Tile detached_tile(Position{1, 1, 7});
  detached_tile.addItemDirect(makeTypedItem(cd, kPickupItemId));
  auto detached_item = detached_tile.removeItem(0u);
  require(detached_item->getInstanceId() != 0u &&
              (detached_item->getInstanceId() >> 32) == 0u,
          "detached tile item must have epoch-0 instance_id");
  map.getTile(p_paste)->addItemDirect(std::move(detached_item));
  const Item *restamped =
      map.getTile(p_paste)->getItem(map.getTile(p_paste)->getItemCount() - 1u);
  require((restamped->getInstanceId() >> 32) != 0u,
          "attaching a detached-tile item to a map tile must assign map epoch");

  // 5. Delete-then-recreate ABA safety on the SAME tile (item & creature)
  SearchSessionState state;
  SearchResultGroup g_item{.item_id = kBackpackId, .title = "backpack", .expanded = true};
  g_item.entries.push_back({.position = p_src,
                            .kind = SearchResultKind::Container,
                            .item_id = kBackpackId,
                            .entity_instance_id = src_bp_id});
  SearchResultGroup g_cr{.key_kind = GroupKeyKind::CreatureName,
                         .title = "Orc",
                         .creature_name = "Orc",
                         .expanded = true};
  g_cr.entries.push_back({.position = p_src,
                          .kind = SearchResultKind::Creature,
                          .item_id = 5,
                          .entity_instance_id = src_cr_id,
                          .creature_name = "Orc"});
  state.applyResults({g_item, g_cr}, 1u);
  state.armCanvasPulse(p_src, src_bp_id, kBackpackId, SearchResultKind::Container);

  map.getTile(p_src)->removeItem(0u);
  map.getTile(p_src)->removeCreature();
  auto recreated_bp = makeTypedItem(cd, kBackpackId);
  map.getTile(p_src)->addItemDirect(std::move(recreated_bp));
  Creature *recreated_cr =
      setTileCreature(map, p_src, "Orc", false, 60, 2, Outfit{.lookType = 5});
  require(map.getTile(p_src)->getItem(0)->getInstanceId() != src_bp_id &&
              recreated_cr->getInstanceId() != src_cr_id,
          "recreated item and creature on same tile must allocate new IDs (ABA)");

  // 6. Bulk cleanup reconciliation (reconcileTrackedEntries) catches mutations
  // even when caller has no per-tile position list.
  require(tracker.reconcileTrackedEntries(state, map, &store, &cd),
          "reconcileTrackedEntries must detect deleted-and-recreated ABA targets");
  require(state.groups[0].entries[0].is_removed &&
              state.groups[1].entries[0].is_removed &&
              !state.canvasPulse().active,
          "stale ABA entries must stay is_removed=true and dismiss canvas pulse");
}

inline void testSmartPulseCurveAndImGuiFallbackGeometry() {
  // 1. Pulse curve via production Utils::computeHighlightPulseIntensity:
  //    active [0..2.0s], ease-out (2.0..2.5s), steady 0.0f >= 2.5s.
  using MapEditor::Core::HighlightContext;
  using MapEditor::Core::HighlightMode;
  using MapEditor::Utils::computeHighlightPulseIntensity;

  for (const HighlightMode mode : {HighlightMode::Classic, HighlightMode::Modern}) {
    const auto pulse = [mode](double t, bool enabled = true) {
      return computeHighlightPulseIntensity(mode, HighlightContext::SearchTarget, enabled, t);
    };
    require(std::abs(pulse(0.0) - 1.0f) < 1e-4f, "pulse must peak at 1.0 at t=0");
    float min_active = 1.0f, max_active = 0.0f;
    for (int i = 0; i <= 40; ++i) {
      const float v = pulse(static_cast<double>(i) * 0.05);
      require(v >= 0.0f && v <= 1.0f, "pulse must stay within [0, 1]");
      min_active = std::min(min_active, v);
      max_active = std::max(max_active, v);
    }
    require(min_active < 0.05f && max_active > 0.95f, "active pulse must oscillate");
    const float mid = pulse(2.25);
    require(mid >= 0.0f && mid <= 0.6f, "settle phase must attenuate pulse");
    require(pulse(2.5) == 0.0f && pulse(10.0) == 0.0f, "pulse must settle to 0.0f >= 2.5s");
  }
  require(computeHighlightPulseIntensity(HighlightMode::Modern,
              HighlightContext::SearchTarget, false, 0.0) == 0.0f,
          "Modern mode with modern_pulse=false must suppress search target pulse");

  // 2. Regression guard for Dear ImGui 1.93.1 _AddRectTinyRounding MSVC /O2 bug:
  // Fallback tile border at high zoom (tile_px ~= 75px, halo_width_px ~= 5.8px)
  // must emit ZERO interior-slashing diagonal triangles.
  TestHarness::ScopedHeadlessImGui imgui;
  ClientDataService cd;
  populateMapTestClientData(cd);
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  SpriteManager sm(std::shared_ptr<MapEditor::IO::ISpriteSource>{}, true);
  ViewSettings vs;
  TestCamera camera;
  SearchTargetPulseOverlay overlay;

  SearchCanvasPulseTarget target{};
  target.position = {3, 3, 7};
  target.entity_instance_id = 0u; // synthetic empty MissingGround -> FallbackTileOutline
  target.kind = SearchResultKind::MissingGround;
  target.epoch = 1u;
  target.active = true;

  TestHarness::runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1280.0f, 720.0f));
    ImGui::Begin("PulseGeomTest");
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const int v0 = dl->VtxBuffer.Size;
    const int i0 = dl->IdxBuffer.Size;
    const unsigned int vcur0 = dl->_VtxCurrentIdx;

    overlay.render(dl, camera, &map, &cd, &sm, 7, 1u, &target, &vs);

    const int v1 = dl->VtxBuffer.Size;
    const int i1 = dl->IdxBuffer.Size;
    require(v1 > v0 && i1 > i0,
            "fallback tile border must emit ImDrawList geometry");

    int interior_slashing_tris = 0;
    const uint32_t halo_col_rgb = IM_COL32(10, 12, 16, 0);
    for (int k = i0; k + 2 < i1; k += 3) {
      const auto &va = dl->VtxBuffer[v0 + (dl->IdxBuffer[k + 0] - vcur0)];
      const auto &vb = dl->VtxBuffer[v0 + (dl->IdxBuffer[k + 1] - vcur0)];
      const auto &vc = dl->VtxBuffer[v0 + (dl->IdxBuffer[k + 2] - vcur0)];
      const bool is_halo_tri = (va.col & 0x00FFFFFFu) == halo_col_rgb;
      if (!is_halo_tri) {
        continue;
      }
      const float dx = std::max({va.pos.x, vb.pos.x, vc.pos.x}) -
                       std::min({va.pos.x, vb.pos.x, vc.pos.x});
      const float dy = std::max({va.pos.y, vb.pos.y, vc.pos.y}) -
                       std::min({va.pos.y, vb.pos.y, vc.pos.y});
      if (dx > 25.0f && dy > 25.0f) {
        ++interior_slashing_tris;
      }
    }
    require(interior_slashing_tris == 0,
            "fallback halo AddRect must not emit corrupted interior triangles");
    ImGui::End();
  });
}

inline void testContextMenuSearchOnMap() {
  using MapEditor::Controllers::SearchController;
  using MapEditor::Controllers::SearchControllerContext;
  using MapEditor::Controllers::SearchSessionBinding;
  using MapEditor::Domain::Search::SearchScope;
  using MapEditor::UI::resolveContextSearchTarget;
  using MapEditor::UI::SelectionContextType;

  ClientDataService cd;
  populateMapTestClientData(cd);

  ChunkedMap map;
  map.createNew(32, 32, 1098);

  const Position p1{5, 5, 7};
  const Position p2{9, 5, 7};
  const Position p3{12, 8, 7};
  setTileGround(map, cd, p1, kGroundId);
  setTileGround(map, cd, p2, kGroundId);
  setTileGround(map, cd, p3, kGroundId);

  Item *sword1 = addTileItem(map, cd, p1, kPickupItemId);
  (void)addTileItem(map, cd, p2, kPickupItemId);
  auto bag = makeTypedItem(cd, kBackpackId);
  bag->addContainerItem(makeTypedItem(cd, kPickupItemId));
  map.getTile(p3)->addItemDirect(std::move(bag));

  (void)setTileCreature(map, p1, "Demon", false, 60, 2, Outfit{.lookType = 35});
  (void)setTileCreature(map, p2, "Demon", false, 60, 2, Outfit{.lookType = 35});

  const Tile *t1 = map.getTile(p1);
  const auto item_only =
      resolveContextSearchTarget(t1, sword1, SelectionContextType::Item);
  require(item_only.hasItem() && item_only.item_server_id == kPickupItemId &&
              !item_only.hasCreature(),
          "explicit Item selection must target item only");

  const auto ground_only = resolveContextSearchTarget(
      t1, t1->getGround(), SelectionContextType::Ground);
  require(ground_only.hasItem() && ground_only.item_server_id == kGroundId &&
              !ground_only.hasCreature(),
          "explicit Ground selection must target ground item only");

  const auto creature_only =
      resolveContextSearchTarget(t1, sword1, SelectionContextType::Creature);
  require(!creature_only.hasItem() && creature_only.hasCreature() &&
              creature_only.creature_name == "Demon",
          "explicit Creature selection must target creature only");

  const auto both_none =
      resolveContextSearchTarget(t1, sword1, SelectionContextType::None);
  require(both_none.hasItem() && both_none.item_server_id == kPickupItemId &&
              both_none.hasCreature() && both_none.creature_name == "Demon",
          "unselected tile with item+creature must expose both search targets");

  Item zero_item(0u);
  Tile unnamed_tile(Position{1, 1, 7});
  unnamed_tile.setCreature(std::make_unique<Creature>(""));
  const auto empty_target = resolveContextSearchTarget(
      &unnamed_tile, &zero_item, SelectionContextType::None);
  require(!empty_target.hasItem() && !empty_target.hasCreature(),
          "zero server_id and unnamed creature must yield empty search target");

  // End-to-end SearchController verification: item (incl. nested container) & creature
  SearchSessionState state;
  SelectionService selection;
  int started_calls = 0;
  SearchController controller(SearchControllerContext{
      .session_resolver =
          [&](uint64_t sid) -> SearchSessionBinding {
            return sid == 1u ? SearchSessionBinding{.map = &map,
                                                    .search_state = &state,
                                                    .selection = &selection,
                                                    .mutation_epoch = 1u}
                             : SearchSessionBinding{};
          },
      .client_data = &cd,
  });
  controller.setOnSearchStarted([&](uint64_t) { ++started_calls; });

  require(controller.startItemSearch(1u, item_only.item_server_id,
                                     SearchScope::Map),
          "startItemSearch from context menu target must start");
  for (int i = 0; i < 16 && state.progress.active; ++i) {
    controller.processFrame(std::chrono::milliseconds(50));
  }
  require(started_calls == 1 && !state.progress.active &&
              state.has_completed_query && state.groups.size() == 1u &&
              state.groups[0].expanded && state.total_matches == 3u,
          "Find Item on Map must find all 3 occurrences (2 loose + 1 nested) and auto-expand");

  require(controller.startCreatureSearch(
              1u, std::string(creature_only.creature_name), SearchScope::Map),
          "startCreatureSearch from context menu target must start");
  for (int i = 0; i < 16 && state.progress.active; ++i) {
    controller.processFrame(std::chrono::milliseconds(50));
  }
  require(started_calls == 2 && !state.progress.active &&
              state.has_completed_query && state.groups.size() == 1u &&
              state.groups[0].expanded && state.total_matches == 2u,
          "Find Creature on Map must find both Demon occurrences and auto-expand");
}

} // namespace SearchLiveTrackingTests
