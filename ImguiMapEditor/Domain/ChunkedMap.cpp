#include "ChunkedMap.h"
#include <limits>
#include <algorithm>
#include <ranges>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Domain {

Tile *ChunkedMap::getTile(int32_t x, int32_t y, int16_t z) const {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }
  return floors_[z].getTile(x, y);
}

Tile *ChunkedMap::getTile(const Position &pos) const {
  return getTile(pos.x, pos.y, pos.z);
}

Tile *ChunkedMap::getOrCreateTile(int32_t x, int32_t y, int16_t z) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }
  Tile *tile = floors_[z].getOrCreateTile(x, y);
  if (tile) {
    tile->setPosition(Position(x, y, z));
  }
  return tile;
}

Tile *ChunkedMap::getOrCreateTile(const Position &pos) {
  return getOrCreateTile(pos.x, pos.y, pos.z);
}

void ChunkedMap::insertOrMergeChunk(int32_t chunk_x, int32_t chunk_y, int16_t z,
                                    std::unique_ptr<Chunk> chunk) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return;
  }
  floors_[z].insertOrMergeChunk(chunk_x, chunk_y, std::move(chunk));
}

void ChunkedMap::setTile(int32_t x, int32_t y, int16_t z,
                         std::unique_ptr<Tile> tile) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return;
  }

  if (tile) {
    tile->setPosition(Position(x, y, z));
  }

  floors_[z].setTile(x, y, std::move(tile));
}

void ChunkedMap::setTile(const Position &pos, std::unique_ptr<Tile> tile) {
  setTile(pos.x, pos.y, pos.z, std::move(tile));
}

std::unique_ptr<Tile> ChunkedMap::removeTile(int32_t x, int32_t y, int16_t z) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }
  return floors_[z].removeTile(x, y);
}

std::unique_ptr<Tile> ChunkedMap::removeTile(const Position &pos) {
  return removeTile(pos.x, pos.y, pos.z);
}

bool ChunkedMap::hasTile(const Position &pos) const {
  return getTile(pos) != nullptr;
}

void ChunkedMap::getVisibleChunks(int32_t min_x, int32_t min_y, int32_t max_x,
                                  int32_t max_y, int16_t floor,
                                  std::vector<Chunk *> &out_result) const {
  if (floor < FLOOR_MIN || floor > FLOOR_MAX) {
    return;
  }
  floors_[floor].getChunksInRegion(min_x, min_y, max_x, max_y, out_result);
}

const Chunk *ChunkedMap::getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z) const {
  if (z < FLOOR_MIN || z > FLOOR_MAX) {
    return nullptr;
  }
  return floors_[z].getChunk(chunk_x, chunk_y);
}

void ChunkedMap::notifySpawnChange(const Position &pos, bool added) {
  if (pos.z < FLOOR_MIN || pos.z > FLOOR_MAX)
    return;

  Tile *tile = getTile(pos);
  if (!tile)
    return; // Should not happen for added=true

  // We can access the chunk via the floor
  int32_t chunk_x = pos.x / Chunk::SIZE;
  int32_t chunk_y = pos.y / Chunk::SIZE;

  // Handle negative coords for chunk index
  if (pos.x < 0 && (pos.x % Chunk::SIZE) != 0)
    chunk_x--;
  if (pos.y < 0 && (pos.y % Chunk::SIZE) != 0)
    chunk_y--;

  Chunk *chunk = floors_[pos.z].getChunk(chunk_x, chunk_y);
  if (chunk) {
    chunk->updateSpawnCount(added ? 1 : -1);
  }
}

size_t ChunkedMap::getTileCount() const {
  size_t count = 0;
  for (const auto &floor : floors_) {
    count += floor.getTileCount();
  }
  return count;
}

size_t ChunkedMap::getTileCount(int16_t floor) const {
  if (floor < FLOOR_MIN || floor > FLOOR_MAX) {
    return 0;
  }
  return floors_[floor].getTileCount();
}

void ChunkedMap::clear() {
  for (auto &floor : floors_) {
    floor.clear();
  }

  width_ = 0;
  height_ = 0;
  description_.clear();
  filename_.clear();
  name_.clear();
  spawn_file_.clear();
  npc_file_.clear();
  house_file_.clear();
  zone_file_.clear();
  is_compressed_ = false;
  client_version_ = 0;
  zones_.clear();
  towns_.clear();
  waypoints_.clear();
  waypoint_lookup_.clear();
  houses_.clear();
  version_ = {};
  has_changes_ = false;
}

std::unique_ptr<ChunkedMap> ChunkedMap::clone() const {
  auto cloned = std::make_unique<ChunkedMap>();

  // Copy metadata
  cloned->width_ = width_;
  cloned->height_ = height_;
  cloned->description_ = description_;
  cloned->filename_ = filename_;
  cloned->name_ = name_;
  cloned->spawn_file_ = spawn_file_;
  cloned->npc_file_ = npc_file_;
  cloned->house_file_ = house_file_;
  cloned->zone_file_ = zone_file_;
  cloned->is_compressed_ = is_compressed_;
  cloned->client_version_ = client_version_;
  cloned->version_ = version_;
  cloned->zones_ = zones_;

  // Deep copy all tiles using Tile::clone()
  for (int16_t z = FLOOR_MIN; z <= FLOOR_MAX; ++z) {
    floors_[z].forEachTile([&](const Tile *tile) {
      if (tile) {
        auto cloned_tile = tile->clone();
        cloned->setTile(tile->getPosition(), std::move(cloned_tile));
      }
    });
  }

  // Copy towns
  cloned->towns_ = towns_;

  // Copy waypoints
  cloned->waypoints_ = waypoints_;
  cloned->waypoint_lookup_ = waypoint_lookup_;

  // Deep copy houses
  for (const auto &[id, house] : houses_) {
    if (house) {
      auto cloned_house = std::make_unique<House>(house->id);
      cloned_house->name = house->name;
      cloned_house->town_id = house->town_id;
      cloned_house->rent = house->rent;
      cloned_house->entry_position = house->entry_position;
      cloned_house->is_guildhall = house->is_guildhall;
      cloned->houses_[id] = std::move(cloned_house);
    }
  }

  cloned->has_changes_ = false; // Clone starts as unmodified

  return cloned;
}

// ========== Metadata ==========

void ChunkedMap::setSize(uint16_t width, uint16_t height) {
  width_ = width;
  height_ = height;
  markChanged();
}

void ChunkedMap::setDescription(const std::string &description) {
  description_ = description;
  markChanged();
}

void ChunkedMap::setFilename(const std::string &filename) {
  filename_ = filename;
}

void ChunkedMap::setName(const std::string &name) {
  name_ = name;
  markChanged();
}

// ========== Creation ==========

void ChunkedMap::createNew(uint16_t width, uint16_t height,
                           uint32_t client_version) {
  createNew(width, height, client_version, 2, 1, 1, "");
}

void ChunkedMap::createNew(uint16_t width, uint16_t height,
                           uint32_t client_version, uint32_t otbm_version,
                           uint32_t items_major, uint32_t items_minor,
                           const std::string &description) {
  clear();
  width_ = width;
  height_ = height;
  client_version_ = client_version;
  version_.client_version = client_version;
  version_.otbm_version = otbm_version;
  version_.items_major_version = items_major;
  version_.items_minor_version = items_minor;
  description_ = description;
  name_ = "New Map";
  has_changes_ = true;
}

// ========== Towns & Waypoints ==========

void ChunkedMap::addTown(uint32_t id, const std::string &name,
                         const Position &temple_pos) {
  towns_.push_back({id, name, temple_pos});
  markChanged();
}

void ChunkedMap::removeTown(uint32_t id) {
  // Use C++20 std::erase_if for clean removal
  if (std::erase_if(towns_, [id](const Town &t) { return t.id == id; }) > 0) {
    markChanged();
  }
}

void ChunkedMap::updateTown(uint32_t id, const std::string &name,
                            const Position &temple) {
  // Use C++20 ranges for clearer intent
  auto it = std::ranges::find(towns_, id, &Town::id);
  if (it != towns_.end()) {
    it->name = name;
    it->temple_position = temple;
    markChanged();
  }
}

ChunkedMap::Town *ChunkedMap::getTown(uint32_t id) {
  auto it = std::ranges::find(towns_, id, &Town::id);
  return (it != towns_.end()) ? &(*it) : nullptr;
}

const ChunkedMap::Town *ChunkedMap::getTown(uint32_t id) const {
  auto it = std::ranges::find(towns_, id, &Town::id);
  return (it != towns_.end()) ? &(*it) : nullptr;
}

uint32_t ChunkedMap::getNextTownId() const {
  if (towns_.empty()) {
    return 1;
  }
  // Use C++20 ranges::max_element with projection
  return std::ranges::max_element(towns_, std::ranges::less{}, &Town::id)->id +
         1;
}

bool ChunkedMap::hasTownWithHouses(uint32_t town_id) const {
  // Use C++20 ranges::any_of
  return std::ranges::any_of(houses_ | std::views::values,
                             [town_id](const auto &house) {
                               return house && house->town_id == town_id;
                             });
}

void ChunkedMap::addWaypoint(const std::string &name, const Position &pos) {
  upsertWaypoint(name, pos);
}

bool ChunkedMap::upsertWaypoint(const std::string &name, const Position &pos) {
  if (name.empty()) {
    return false;
  }

  auto same_name =
      std::ranges::find(waypoints_, name, &Waypoint::name);
  if (same_name != waypoints_.end()) {
    waypoint_lookup_.erase(positionToKey(same_name->position));
    same_name->position = pos;
    waypoint_lookup_[positionToKey(pos)] =
        static_cast<size_t>(std::distance(waypoints_.begin(), same_name));
    markChanged();
    return true;
  }

  if (auto *existing = getWaypointAtMutable(pos)) {
    existing->name = name;
    markChanged();
    return true;
  }

  waypoints_.push_back({name, pos});
  waypoint_lookup_[positionToKey(pos)] = waypoints_.size() - 1;
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointAt(const Position &pos) {
  auto it = waypoint_lookup_.find(positionToKey(pos));
  if (it == waypoint_lookup_.end()) {
    return false;
  }

  const size_t index = it->second;
  if (index >= waypoints_.size()) {
    waypoint_lookup_.erase(it);
    return false;
  }

  waypoints_.erase(waypoints_.begin() + static_cast<ptrdiff_t>(index));
  waypoint_lookup_.clear();
  for (size_t i = 0; i < waypoints_.size(); ++i) {
    waypoint_lookup_[positionToKey(waypoints_[i].position)] = i;
  }
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointByName(const std::string &name) {
  auto it = std::ranges::find(waypoints_, name, &Waypoint::name);
  if (it == waypoints_.end()) {
    return false;
  }

  return removeWaypointAt(it->position);
}

void ChunkedMap::addHouse(std::unique_ptr<House> house) {
  if (house) {
    houses_[house->id] = std::move(house);
    markChanged();
  }
}

House *ChunkedMap::getHouse(uint32_t id) {
  auto it = houses_.find(id);
  if (it != houses_.end()) {
    return it->second.get();
  }
  return nullptr;
}

void ChunkedMap::addZone(uint16_t id, const std::string &name) {
  if (id == 0 || name.empty()) {
    return;
  }
  zones_[id] = name;
  markChanged();
}

void ChunkedMap::removeZone(uint16_t id) {
  if (zones_.erase(id) > 0) {
    markChanged();
  }
}

std::string ChunkedMap::getZoneName(uint16_t id) const {
  auto it = zones_.find(id);
  return (it != zones_.end()) ? it->second : std::string{};
}

void ChunkedMap::clearZones() {
  if (!zones_.empty()) {
    zones_.clear();
    markChanged();
  }
}

} // namespace Domain
} // namespace MapEditor
