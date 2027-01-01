#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace {

using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Item;
using MapEditor::Domain::Position;
using MapEditor::Domain::Tile;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testTileLifecycleAndChunkBoundaries() {
  ChunkedMap map;
  map.createNew(256, 256, 1098);
  require(map.getWidth() == 256 && map.getHeight() == 256, "map size mismatch");
  require(map.getTileCount() == 0, "new map should be empty");

  const Position p1{31, 31, 7};
  const Position p2{32, 32, 7};
  const Position p3{0, 0, 0};
  const Position p4{100, 100, 15};

  require(!map.hasTile(p1), "p1 should not exist initially");
  require(map.getTile(p1) == nullptr, "getTile(p1) should be null");

  Tile *t1 = map.getOrCreateTile(p1);
  require(t1 != nullptr && t1->getPosition() == p1, "getOrCreateTile(p1) failed");
  t1->setGround(std::make_unique<Item>(100));

  auto t2 = std::make_unique<Tile>(p2);
  t2->setGround(std::make_unique<Item>(101));
  map.setTile(p2, std::move(t2));

  map.getOrCreateTile(p3)->setGround(std::make_unique<Item>(102));
  map.getOrCreateTile(p4)->setGround(std::make_unique<Item>(103));

  require(map.getTileCount() == 4, "expected 4 tiles");
  require(map.getTile(p1)->getGround()->getServerId() == 100, "p1 ground mismatch");
  require(map.getTile(p2)->getGround()->getServerId() == 101, "p2 ground mismatch");
  require(map.getChunk(0, 0, 7) != nullptr, "chunk (0,0,7) should exist");
  require(map.getChunk(1, 1, 7) != nullptr, "chunk (1,1,7) should exist");
  require(map.getChunk(5, 5, 7) == nullptr, "empty chunk should be null");

  // Negative coordinates across floor-division boundary
  const Position neg{-1, -33, 7};
  map.getOrCreateTile(neg)->setGround(std::make_unique<Item>(200));
  require(map.getTile(neg) != nullptr, "negative coord tile missing");
  require(map.getChunk(-1, -2, 7) != nullptr, "negative chunk (-1,-2,7) missing");

  // Iterate all tiles
  std::unordered_set<uint64_t> seen;
  map.forEachTile([&](const Tile *tile) {
    if (tile) seen.insert(tile->getPosition().pack());
  });
  require(seen.size() == 5, "forEachTile should visit 5 tiles");

  // Remove tile
  map.removeTile(p1);
  require(!map.hasTile(p1) && map.getTile(p1) == nullptr, "removeTile failed");
  require(map.getTileCount() == 4, "tile count should drop to 4");

  map.clear();
  require(map.getTileCount() == 0, "clear should empty map");
}

void testTownsAndWaypoints() {
  ChunkedMap map;
  map.createNew(128, 128, 1098);

  map.addTown(1, "Thais", Position{100, 100, 7});
  map.addTown(2, "Carlin", Position{50, 50, 7});
  require(map.getTowns().size() == 2, "expected 2 towns");

  map.updateTown(1, "Thais City", Position{101, 102, 7});
  const auto *thais = map.getTown(1);
  require(thais != nullptr && thais->name == "Thais City" &&
              thais->temple_position == Position{101, 102, 7},
          "updateTown failed");

  map.removeTown(2);
  require(map.getTown(2) == nullptr && map.getTowns().size() == 1, "removeTown failed");

  map.addWaypoint("Depot", Position{10, 20, 7});
  require(map.getWaypoints().size() == 1, "expected 1 waypoint");
  require(map.upsertWaypoint("Depot", Position{15, 25, 7}), "upsertWaypoint update failed");
  require(map.getWaypoints().size() == 1 &&
              map.getWaypoints()[0].position == Position{15, 25, 7},
          "upsertWaypoint did not update position");

  require(map.removeWaypointAt(Position{15, 25, 7}), "removeWaypointAt failed");
  require(map.getWaypoints().empty(), "waypoints should be empty");

  map.addWaypoint("Temple", Position{30, 40, 7});
  require(map.removeWaypointByName("Temple"), "removeWaypointByName failed");
  require(map.getWaypoints().empty(), "waypoints should be empty after remove by name");
}

void testChunkPodiumCountAndContainerAccessor() {
  // 1. Domain::Item read-only getContainerItems() must never allocate ExtendedAttributes
  Item plain_item(2376);
  require(!plain_item.hasExtendedAttributes() &&
              plain_item.getContainerItems().empty() &&
              !plain_item.hasExtendedAttributes(),
          "getContainerItems() const must not allocate ExtendedAttributes");
  plain_item.insertContainerItem(0, nullptr);
  auto empty_taken = plain_item.takeContainerItems();
  require(empty_taken.empty() && !plain_item.hasExtendedAttributes(),
          "insertContainerItem(0, nullptr) and takeContainerItems() on plain item must not allocate extended_");

  plain_item.addContainerItem(std::make_unique<Item>(2148));
  require(plain_item.hasExtendedAttributes() &&
              plain_item.getContainerItems().size() == 1u,
          "addContainerItem() must allocate and store container children");
  auto removed_child = plain_item.removeContainerItem(0);
  require(removed_child != nullptr && removed_child->getServerId() == 2148u &&
              !plain_item.hasExtendedAttributes(),
          "removeContainerItem(0) must release extended_ when container becomes empty");

  plain_item.addContainerItem(std::make_unique<Item>(2148));
  const size_t erased_count = plain_item.eraseContainerItemsIf(
      [](const std::unique_ptr<Item> &child) {
        return child && child->getServerId() == 2148u;
      });
  require(erased_count == 1u && !plain_item.hasExtendedAttributes(),
          "eraseContainerItemsIf() must release extended_ when container becomes empty");

  plain_item.addContainerItem(std::make_unique<Item>(2148));
  auto taken_children = plain_item.takeContainerItems();
  require(taken_children.size() == 1u &&
              taken_children[0]->getServerId() == 2148u &&
              !plain_item.hasExtendedAttributes(),
          "takeContainerItems() must release extended_ when container becomes empty");

  // 2. Chunk::podium_count_ / hasPodiumOutfits() across all tile & chunk mutations
  ChunkedMap map;
  map.createNew(128, 128, 1340);
  const Position p1{5, 5, 7};
  const Position p2{6, 5, 7};
  Tile *t1 = map.getOrCreateTile(p1);
  auto *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr && !chunk->hasPodiumOutfits() &&
              chunk->getPodiumCount() == 0u,
          "new chunk should have 0 podiums");

  // Add item with podium data
  auto pod1 = std::make_unique<Item>(35973);
  pod1->setPodiumData(MapEditor::Domain::PodiumData{.look_type = 128});
  t1->addItem(std::move(pod1));
  require(chunk->hasPodiumOutfits() && chunk->getPodiumCount() == 1u,
          "addItem with podium must increment chunk podium_count_");

  // Mutate existing item in place via setPodiumData / clearPodiumData + markDirty
  t1->addItem(std::make_unique<Item>(35973));
  require(chunk->getPodiumCount() == 1u,
          "plain podium item without PodiumData must not increment podium_count_");
  t1->getItem(1)->setPodiumData(MapEditor::Domain::PodiumData{.look_type = 130});
  t1->markDirty();
  require(chunk->getPodiumCount() == 2u,
          "in-place setPodiumData + markDirty must increment chunk podium_count_");
  t1->getItem(1)->clearPodiumData();
  t1->markDirty();
  require(chunk->getPodiumCount() == 1u,
          "in-place clearPodiumData + markDirty must decrement chunk podium_count_");

  // Ground with podium + emplaceGround(..., mark_dirty=false)
  auto gpod = std::make_unique<Item>(100);
  gpod->setPodiumData(MapEditor::Domain::PodiumData{.look_type = 131});
  t1->setGround(std::move(gpod));
  require(chunk->getPodiumCount() == 2u,
          "setGround with podium must increment podium_count_");
  t1->emplaceGround(100, nullptr, 1, false);
  require(chunk->getPodiumCount() == 1u,
          "emplaceGround(mark_dirty=false) replacing podium ground must decrement podium_count_");

  // removeItem and clearItems
  (void)t1->removeItem(0);
  require(!chunk->hasPodiumOutfits() && chunk->getPodiumCount() == 0u,
          "removeItem must decrement podium_count_ to 0");

  // setTile + TileSnapshot undo/redo + removeTile
  MapEditor::Domain::History::HistoryManager history;
  history.beginOperation("Place podium via setTile",
                         MapEditor::Domain::History::ActionType::Properties);
  history.recordTileBefore(p2, map.getTile(p2));
  auto t2 = std::make_unique<Tile>(p2);
  auto pod2 = std::make_unique<Item>(35973);
  pod2->setPodiumData(MapEditor::Domain::PodiumData{.look_type = 132});
  t2->addItem(std::move(pod2));
  map.setTile(p2, std::move(t2));
  history.endOperation(&map);
  require(chunk->getPodiumCount() == 1u && chunk->hasPodiumOutfits(),
          "setTile with podium must increment chunk podium_count_");

  require(!history.undo(&map).empty() && chunk->getPodiumCount() == 0u &&
              !chunk->hasPodiumOutfits(),
          "TileSnapshot undo must decrement chunk podium_count_ to 0");
  require(!history.redo(&map).empty() && chunk->getPodiumCount() == 1u &&
              chunk->hasPodiumOutfits(),
          "TileSnapshot redo must restore chunk podium_count_ to 1");

  // Chunk::mergeFrom
  auto src_chunk = std::make_unique<MapEditor::Domain::Chunk>();
  src_chunk->world_x = 0;
  src_chunk->world_y = 0;
  Tile *src_tile = src_chunk->emplaceTile(7, 5, Position{7, 5, 7}, false);
  auto pod3 = std::make_unique<Item>(35973);
  pod3->setPodiumData(MapEditor::Domain::PodiumData{.look_type = 133});
  src_tile->addItem(std::move(pod3));
  require(src_chunk->getPodiumCount() == 1u, "src_chunk podium count");
  map.insertOrMergeChunk(0, 0, 7, std::move(src_chunk));
  require(chunk->getPodiumCount() == 2u,
          "Chunk::mergeFrom must accumulate podium_count_");

  (void)map.removeTile(p2);
  (void)map.removeTile(Position{7, 5, 7});
  require(chunk->getPodiumCount() == 0u && !chunk->hasPodiumOutfits(),
          "removeTile must drop podium_count_ back to 0");
}

} // namespace

TME_TEST_MAIN(ChunkedMapTests) {
  try {
    testTileLifecycleAndChunkBoundaries();
    testTownsAndWaypoints();
    testChunkPodiumCountAndContainerAccessor();
    std::cout << "ChunkedMapTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ChunkedMapTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
