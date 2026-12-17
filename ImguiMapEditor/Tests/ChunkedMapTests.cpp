#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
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

} // namespace

int main() {
  try {
    testTileLifecycleAndChunkBoundaries();
    testTownsAndWaypoints();
    std::cout << "ChunkedMapTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ChunkedMapTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
