#include "Application/ClientVersionManager.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryConfig.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/Position.h"
#include "Domain/Selection/ISelectionSnapshotProvider.h"
#include "Domain/Selection/SelectionSnapshot.h"
#include "Domain/Tile.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Tests/TestBrushModeHelper.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::unique_ptr<ChunkedMap> makeTestMap() {
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(64, 64, 1098);
  return map;
}

void applyGroundEdit(MapInstance &doc, const Position &pos, uint16_t item_id,
                     const std::string &desc) {
  auto *map = doc.getMap();
  auto &history = doc.getHistoryManager();
  history.beginOperation(desc, ActionType::Draw);
  history.recordTileBefore(pos, map->getTile(pos));
  map->getOrCreateTile(pos)->setGround(std::make_unique<Item>(item_id));
  history.endOperation(map);
  doc.setModified(true);
}

class DummySelectionProvider final
    : public Selection::ISelectionSnapshotProvider {
public:
  Selection::SelectionSnapshot current;
  Selection::SelectionSnapshot createSnapshot() const override {
    return current;
  }
  void restoreSnapshot(const Selection::SelectionSnapshot &snapshot) override {
    current = snapshot;
  }
};

void testEditUndoRedoAndMidStackSavePoint() {
  MapInstance doc(makeTestMap());
  auto &history = doc.getHistoryManager();
  const Position p0{10, 10, 7};

  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == 0u,
          "Fresh MapInstance must start clean at revision 0 save-point");

  // 1. Edit -> Undo returns clean -> Redo returns dirty.
  applyGroundEdit(doc, p0, 100u, "Edit 1");
  require(doc.isModified() && !history.isAtSavePoint() &&
              history.currentRevisionId() == 1u,
          "Edit 1 must mark doc modified and advance revision to 1");

  require(!doc.undo().empty(), "Undo Edit 1 must succeed");
  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == 0u,
          "Undo back to initial revision must restore clean state");

  require(!doc.redo().empty(), "Redo Edit 1 must succeed");
  require(doc.isModified() && !history.isAtSavePoint() &&
              history.currentRevisionId() == 1u,
          "Redo away from save-point must mark doc dirty");

  // 2. Save mid-stack -> Undo dirty -> Redo clean.
  applyGroundEdit(doc, p0, 101u, "Edit 2");
  doc.setModified(false); // Marks save-point at rev 2.
  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == 2u,
          "setModified(false) must mark save-point at revision 2");

  applyGroundEdit(doc, p0, 102u, "Edit 3");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Edit 3 after mid-stack save must dirty doc");

  require(!doc.undo().empty(), "Undo Edit 3 must succeed");
  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == 2u,
          "Undo Edit 3 back to saved revision 2 must be clean");

  require(!doc.undo().empty(), "Undo Edit 2 must succeed");
  require(doc.isModified() && !history.isAtSavePoint() &&
              history.currentRevisionId() == 1u,
          "Undo past mid-stack save-point to rev 1 must be dirty");

  require(!doc.redo().empty(), "Redo Edit 2 must succeed");
  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == 2u,
          "Redo back onto mid-stack save-point rev 2 must be clean");

  require(!doc.redo().empty(), "Redo Edit 3 must succeed");
  require(doc.isModified() && !history.isAtSavePoint() &&
              history.currentRevisionId() == 3u,
          "Redo past save-point to rev 3 must be dirty");
}

void testRedoTailTruncationInvalidatesSavePoint() {
  MapInstance doc(makeTestMap());
  auto &history = doc.getHistoryManager();
  const Position p0{12, 12, 7};

  // Edit 1, Edit 2, Save at 2, Undo to 1, Edit 2b -> truncates saved rev 2!
  applyGroundEdit(doc, p0, 100u, "Edit 1");
  applyGroundEdit(doc, p0, 101u, "Edit 2");
  doc.setModified(false); // Save at rev 2.
  require(!doc.isModified() && history.isAtSavePoint(),
          "Saved at Edit 2 must be clean");

  require(!doc.undo().empty(), "Undo to Edit 1 must succeed");
  require(doc.isModified() && !history.isAtSavePoint(),
          "At Edit 1 after saving at Edit 2 must be dirty");

  applyGroundEdit(doc, p0, 202u, "Edit 2b");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Diverging branch Edit 2b must invalidate truncated save-point");

  require(!doc.undo().empty(), "Undo Edit 2b to Edit 1 must succeed");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Undoing Edit 2b to Edit 1 must remain dirty");

  require(!doc.undo().empty(), "Undo Edit 1 to initial state must succeed");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Undoing all the way to rev 0 after saving at discarded rev 2 must stay dirty");

  require(!doc.redo().empty(), "Redo Edit 1 must succeed");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Redo to Edit 1 must remain dirty");

  require(!doc.redo().empty(), "Redo Edit 2b must succeed");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Redo to Edit 2b must never falsely match discarded save-point rev 2");

  // Positive control: truncating entries AFTER an intact save-point keeps it valid.
  doc.setModified(false); // Save at Edit 2b.
  const uint64_t saved_branch_rev = history.currentRevisionId();
  applyGroundEdit(doc, p0, 303u, "Edit 3a");
  require(!doc.undo().empty() && !doc.isModified() && history.isAtSavePoint(),
          "Undo Edit 3a returns to intact save-point");
  applyGroundEdit(doc, p0, 304u, "Edit 3b");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Edit 3b moves ahead of intact save-point");
  require(!doc.undo().empty(), "Undo Edit 3b must succeed");
  require(!doc.isModified() && history.isAtSavePoint() &&
              history.currentRevisionId() == saved_branch_rev,
          "Truncating entries strictly ahead of save-point must preserve save-point");
}

void testCircularBufferFrontEvictionAndClear() {
  const Position p0{14, 14, 7};

  // 1. Capacity cap eviction invalidates saved rev 0 once entry 1 is evicted.
  {
    HistoryConfig cfg{};
    cfg.max_entries = 3u;
    MapInstance doc(makeTestMap(), cfg);
    auto &history = doc.getHistoryManager();

    applyGroundEdit(doc, p0, 100u, "E1");
    applyGroundEdit(doc, p0, 101u, "E2");
    applyGroundEdit(doc, p0, 102u, "E3");
    // Buffer full [E1, E2, E3], base=0 == saved=0 still reachable.
    applyGroundEdit(doc, p0, 103u, "E4"); // Evicts E1 -> base=1 > saved=0!

    size_t undo_count = 0u;
    while (doc.canUndo()) {
      require(!doc.undo().empty(), "Undo remaining entry must succeed");
      ++undo_count;
      require(doc.isModified() && !history.isAtSavePoint(),
              "After capacity eviction past save-point, every undo must stay dirty");
    }
    require(undo_count == 3u, "Capacity-3 buffer must retain exactly 3 entries");
    require(doc.isModified() && !history.isAtSavePoint(),
            "Undoing to oldest retained entry after eviction must remain dirty");
  }

  // 2. Exact boundary: saving at E1 and evicting E1 leaves base==1==saved reachable!
  {
    HistoryConfig cfg{};
    cfg.max_entries = 2u;
    MapInstance doc(makeTestMap(), cfg);
    auto &history = doc.getHistoryManager();

    applyGroundEdit(doc, p0, 100u, "E1");
    doc.setModified(false); // saved = 1
    applyGroundEdit(doc, p0, 101u, "E2");
    applyGroundEdit(doc, p0, 102u, "E3"); // Evicts E1 -> base = 1 == saved!
    require(!doc.undo().empty() && doc.isModified(),
            "Undo E3 to rev 2 must be dirty");
    require(!doc.undo().empty() && !doc.isModified() && history.isAtSavePoint(),
            "Undo E2 to base rev 1 must reach intact save-point");

    // Push 3 more edits to evict E2 (base advances past 1 -> invalidates saved=1).
    applyGroundEdit(doc, p0, 103u, "E4");
    applyGroundEdit(doc, p0, 104u, "E5");
    applyGroundEdit(doc, p0, 105u, "E6");
    while (doc.canUndo()) {
      (void)doc.undo();
    }
    require(doc.isModified() && !history.isAtSavePoint(),
            "Evicting past saved rev 1 must invalidate save-point");
  }

  // 3. Memory-limit front eviction invalidates save-point.
  {
    HistoryConfig cfg{};
    cfg.max_entries = 64u;
    cfg.max_memory_bytes = 2048u;
    MapInstance doc(makeTestMap(), cfg);
    auto &history = doc.getHistoryManager();
    auto *map = doc.getMap();

    for (uint16_t step = 0; step < 8u; ++step) {
      history.beginOperation("Bulk " + std::to_string(step), ActionType::Draw);
      for (int32_t x = 0; x < 16; ++x) {
        const Position p{x, static_cast<int32_t>(step), 7};
        history.recordTileBefore(p, map->getTile(p));
        auto *tile = map->getOrCreateTile(p);
        tile->setGround(std::make_unique<Item>(static_cast<uint16_t>(100u + step)));
        auto note = std::make_unique<Item>(500u, 1u);
        note->setText("memory_limit_payload_" + std::to_string(step) + "_" +
                      std::to_string(x));
        tile->addItemDirect(std::move(note));
      }
      history.endOperation(map);
      doc.setModified(true);
    }

    while (doc.canUndo()) {
      (void)doc.undo();
    }
    require(doc.isModified() && !history.isAtSavePoint(),
            "Memory-limit front eviction must invalidate save-point");
  }

  // 4. clear() advances base_revision_id_ and invalidates save-point.
  {
    MapInstance doc(makeTestMap());
    auto &history = doc.getHistoryManager();
    const uint64_t next_before = history.nextRevisionId();
    history.clear();
    require(!history.isAtSavePoint() &&
                history.currentRevisionId() == next_before &&
                history.nextRevisionId() == next_before + 1u,
            "clear() must advance base_revision_id_ and invalidate save-point");
  }
}

void testNoOpOperationDoesNotAdvanceRevisionOrDirtyMap() {
  MapInstance doc(makeTestMap());
  auto *map = doc.getMap();
  auto &history = doc.getHistoryManager();
  const Position p0{20, 20, 7};
  map->getOrCreateTile(p0)->setGround(std::make_unique<Item>(100u));

  const uint64_t rev0 = history.currentRevisionId();
  const uint64_t next0 = history.nextRevisionId();

  // Empty begin/end with 0 tiles and 0 metadata deltas.
  history.beginOperation("Empty op", ActionType::Draw);
  history.endOperation(map);
  require(!history.canUndo() && history.currentRevisionId() == rev0 &&
              history.nextRevisionId() == next0 && history.isAtSavePoint() &&
              !doc.isModified(),
          "Empty beginOperation/endOperation must not push or advance revision");

  // Recorded tile left byte-for-byte identical.
  history.beginOperation("Identical tile op", ActionType::Draw);
  history.recordTileBefore(p0, map->getTile(p0));
  history.endOperation(map);
  require(!history.canUndo() && history.currentRevisionId() == rev0 &&
              history.nextRevisionId() == next0 && history.isAtSavePoint() &&
              !doc.isModified(),
          "No-op tile delta must not push or advance revision");

  // Selection-only begin/end with 0 tile/metadata changes.
  DummySelectionProvider sel;
  history.beginOperation("Selection only op", ActionType::Other, &sel);
  history.endOperation(map, &sel);
  require(!history.canUndo() && history.currentRevisionId() == rev0 &&
              history.nextRevisionId() == next0 && history.isAtSavePoint() &&
              !doc.isModified(),
          "Zero-delta op with selection must not push or advance revision");
}

void testZeroInvalidateAllOnUndoToSavePoint() {
  Rendering::RenderingManager rendering;
  AppLogic::MapTabManager tabs;
  tabs.setRenderingManager(&rendering);

  MapCallbackWiring::wire(AppWiringContext{
      .tab_manager = &tabs,
      .rendering_manager = &rendering,
  });

  tabs.openMap(makeTestMap(), Utils::toUtf8Path("savepoint.otbm"));
  auto *session = tabs.getSession(0);
  auto *state = rendering.getRenderState(session->getID());
  require(session != nullptr && state != nullptr,
          "Session and RenderState must exist");

  const Position pos{8, 8, 7};
  const int32_t cx = floorDivChunk(pos.x);
  const int32_t cy = floorDivChunk(pos.y);
  auto *chunk = state->chunk_cache.getOrCreate(cx, cy, 7);
  chunk->valid = true;
  const uint64_t gen0 = state->chunk_cache.getGlobalGeneration();

  auto *map = session->getMap();
  auto &history = session->getHistoryManager();
  history.beginOperation("Paint tile", ActionType::Draw);
  history.recordTileBefore(pos, map->getTile(pos));
  map->getOrCreateTile(pos)->setGround(std::make_unique<Item>(100u));
  history.endOperation(map);
  session->notifyTilesMutated(std::span<const Position>(&pos, 1u));
  require(session->isModified(), "Session must be modified after edit");

  chunk->valid = true;
  require(!session->undo().empty(), "Session undo must succeed");
  require(!session->isModified() && history.isAtSavePoint(),
          "Session undo back to save-point must mark session clean");
  require(!chunk->valid && state->chunk_cache.getGlobalGeneration() == gen0,
          "Undo back to save-point must invalidate only touched chunk, never invalidateAll()");

  chunk->valid = true;
  require(!session->redo().empty(), "Session redo must succeed");
  require(session->isModified() && !history.isAtSavePoint(),
          "Session redo away from save-point must mark session dirty");
  require(!chunk->valid && state->chunk_cache.getGlobalGeneration() == gen0,
          "Redo away from save-point must invalidate only touched chunk, never invalidateAll()");
}

void testCancelledBrushStrokeLeavesCleanMapClean() {
  Services::ClientDataService cd;
  {
    ItemType grass;
    grass.server_id = 100u;
    grass.client_id = 100u;
    grass.group = ItemGroup::Ground;
    cd.getItemTypes().push_back(grass);

    ItemType stone;
    stone.server_id = 500u;
    stone.client_id = 500u;
    stone.group = ItemGroup::None;
    cd.getItemTypes().push_back(stone);
    cd.rebuildItemIndexes();
  }

  Brushes::BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto *raw_brush = reg.getOrCreateRAWBrush(500u);
  require(raw_brush != nullptr, "Expected RAW brush 500");

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);

  Rendering::RenderingManager rendering;
  ClientVersionManager version_manager;
  AppLogic::MapTabManager tabs;
  tabs.setClientData(&cd);
  tabs.setRenderingManager(&rendering);

  Brushes::BrushController ctrl;
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  MapCallbackWiring::wire(AppWiringContext{
      .version_manager = &version_manager,
      .tab_manager = &tabs,
      .rendering_manager = &rendering,
  });
  MapCallbackWiring::wireBrushController(&ctrl, &tabs);

  auto init_map = makeTestMap();
  const Position p0{5, 5, 7};
  const Position p1{6, 5, 7};
  init_map->getOrCreateTile(p0)->emplaceGround(100u,
                                               cd.getItemTypeByServerId(100u));
  init_map->getOrCreateTile(p1)->emplaceGround(100u,
                                               cd.getItemTypeByServerId(100u));

  tabs.openMap(std::move(init_map), {});
  auto *session = tabs.getSession(0);
  auto *state = rendering.getRenderState(session->getID());
  require(session != nullptr && state != nullptr,
          "Session and RenderState must exist");

  ctrl.initialize(session->getMap(), &session->getHistoryManager(), &cd,
                  session->getID());
  ::TestHarness::setTestBrush(ctrl, raw_brush);

  require(!version_manager.hasWorkspaceMappingIntent(),
          "Precondition: MapCallbackWiring sessionModifiedCallback has not fired yet");

  auto *chunk =
      state->chunk_cache.getOrCreate(floorDivChunk(p0.x), floorDivChunk(p0.y), 7);
  chunk->valid = true;
  const uint64_t gen0 = state->chunk_cache.getGlobalGeneration();

  // 1. Cancelled stroke on clean map leaves isModified() == false and rolls back tiles.
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(p0);
  ctrl.continueStroke(p1);
  require(!chunk->valid, "Active stroke must visually invalidate chunk");
  require(!session->isModified() &&
              !version_manager.hasWorkspaceMappingIntent(),
          "Uncommitted active stroke must not prematurely dirty clean map or fire MapCallbackWiring modified hook");

  chunk->valid = true;
  ctrl.cancelStroke();
  require(!ctrl.isInStroke() && !session->isModified() &&
              session->getHistoryManager().isAtSavePoint() &&
              !session->canUndo() &&
              !version_manager.hasWorkspaceMappingIntent(),
          "Cancelled BrushStrokeSession stroke on clean map must leave isModified() == false and not trigger MapCallbackWiring modified hook");
  require(session->getMap()->getTile(p0)->getItemCount() == 0u &&
              session->getMap()->getTile(p1)->getItemCount() == 0u,
          "Cancelled stroke must roll back painted items");
  require(!chunk->valid && state->chunk_cache.getGlobalGeneration() == gen0,
          "Visual rollback must invalidate rolled-back chunk without invalidateAll()");

  // 2. Cancelled stroke on an already-dirty map preserves dirty state.
  session->setModified(true);
  require(session->isModified() && version_manager.hasWorkspaceMappingIntent(),
          "Precondition: map marked dirty and MapCallbackWiring modified hook updated workspace intent");
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(p0);
  ctrl.cancelStroke();
  require(session->isModified() &&
              session->getMap()->getTile(p0)->getItemCount() == 0u,
          "Cancelled stroke on dirty map must preserve isModified() == true");

  // 3. Committed stroke marks dirty via real MapCallbackWiring hooks, and Undo returns to clean save-point.
  session->setModified(false);
  version_manager.releaseAll();
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(p0);
  require(ctrl.endStroke(), "Committed stroke must return true");
  require(session->isModified() && session->canUndo() &&
              version_manager.hasWorkspaceMappingIntent() &&
              state->chunk_cache.getGlobalGeneration() == gen0 &&
              session->getMap()->getTile(p0)->getItemCount() == 1u,
          "Committed stroke must fire real MapCallbackWiring modified hook without invalidateAll()");
  require(!session->undo().empty() && !session->isModified() &&
              session->getHistoryManager().isAtSavePoint(),
          "Undoing committed stroke must return map to clean save-point");
}

void testDisplayNameUntitledStar() {
  MapInstance doc(makeTestMap());
  require(doc.getDisplayName() == "Untitled",
          "Clean untitled MapInstance must display 'Untitled'");

  doc.setModified(true);
  require(doc.getDisplayName() == "Untitled*",
          "Modified untitled MapInstance must display 'Untitled*'");

  doc.setModified(false);
  require(doc.getDisplayName() == "Untitled",
          "Cleaned untitled MapInstance must display 'Untitled'");

  doc.setFilePath(Utils::toUtf8Path("maps/world.otbm"));
  require(doc.getDisplayName() == "world",
          "Clean named MapInstance must display stem without '*'");

  doc.setModified(true);
  require(doc.getDisplayName() == "world*",
          "Modified named MapInstance must display stem with '*'");
}

void testEmptyDescriptionUndoRedoBoundsAndProfileCallbacks() {
  MapInstance doc(makeTestMap());
  auto *map = doc.getMap();
  auto &history = doc.getHistoryManager();

  uint16_t observed_w = 0u;
  uint16_t observed_h = 0u;
  int bounds_cb_calls = 0;
  int profile_cb_calls = 0;
  int tiles_cb_calls = 0;
  doc.setOnMapBoundsChangedCallback([&](uint16_t w, uint16_t h) {
    ++bounds_cb_calls;
    observed_w = w;
    observed_h = h;
  });
  doc.setOnFormatProfileChangedCallback([&]() { ++profile_cb_calls; });
  doc.setOnTilesMutatedCallback(
      [&](std::span<const Position>) { ++tiles_cb_calls; });

  const Position p0{10, 10, 7};
  // Push an operation with an EMPTY description changing tile, bounds, and profile.
  history.beginOperation("", ActionType::Properties);
  history.recordTileBefore(p0, map->getTile(p0));
  history.recordMapSizeBefore(map);
  history.recordMapPropertiesBefore(map);
  map->getOrCreateTile(p0)->setGround(std::make_unique<Item>(100u));
  map->setSize(128u, 96u);
  MapFormatProfile split_profile = map->getFormatProfile();
  split_profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  map->setFormatProfile(split_profile);
  history.endOperation(map);
  doc.setModified(true);

  // Undo must detect revision change even though description is empty!
  const std::string undone_desc = doc.undo();
  require(undone_desc.empty(), "Expected empty description returned by undo");
  require(!doc.isModified() && history.isAtSavePoint(),
          "Undo of empty-description op must restore clean save-point via revision ID");
  require(tiles_cb_calls == 1 && bounds_cb_calls == 1 &&
              observed_w == 64u && observed_h == 64u &&
              profile_cb_calls == 1,
          "Undo must fire tiles, bounds (64x64), and format profile callbacks");

  // Redo must likewise detect revision change and fire bounds & profile callbacks!
  const std::string redone_desc = doc.redo();
  require(redone_desc.empty(), "Expected empty description returned by redo");
  require(doc.isModified() && !history.isAtSavePoint(),
          "Redo of empty-description op must mark document modified");
  require(tiles_cb_calls == 2 && bounds_cb_calls == 2 &&
              observed_w == 128u && observed_h == 96u &&
              profile_cb_calls == 2,
          "Redo must fire tiles, bounds (128x96), and format profile callbacks");
}

} // namespace

TME_TEST_MAIN(HistorySavePointTests) {
  try {
    testEditUndoRedoAndMidStackSavePoint();
    testRedoTailTruncationInvalidatesSavePoint();
    testCircularBufferFrontEvictionAndClear();
    testNoOpOperationDoesNotAdvanceRevisionOrDirtyMap();
    testZeroInvalidateAllOnUndoToSavePoint();
    testCancelledBrushStrokeLeavesCleanMapClean();
    testDisplayNameUntitledStar();
    testEmptyDescriptionUndoRedoBoundsAndProfileCallbacks();
    std::cout << "HistorySavePointTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "HistorySavePointTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
