#include "ChunkedMap.h"

#include <algorithm>
#include <cctype>
#include <ranges>
#include <string_view>

namespace MapEditor::Domain {
namespace {

std::string toLowerAscii(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (char ch : value) {
    out.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

bool posLess(const Position &a, const Position &b) noexcept {
  if (a.z != b.z) return a.z < b.z;
  if (a.y != b.y) return a.y < b.y;
  return a.x < b.x;
}

} // namespace

// ========== Towns ==========

void ChunkedMap::addTown(uint32_t id, const std::string &name,
                         const Position &temple_pos) {
  towns_.push_back({id, name, temple_pos});
  markChanged();
}

void ChunkedMap::removeTown(uint32_t id) {
  if (std::erase_if(towns_, [id](const Town &t) { return t.id == id; }) > 0) {
    markChanged();
  }
}

void ChunkedMap::updateTown(uint32_t id, const std::string &name,
                            const Position &temple) {
  auto it = std::ranges::find(towns_, id, &Town::id);
  if (it != towns_.end()) {
    it->name = name;
    it->temple_position = temple;
    markChanged();
  }
}

bool ChunkedMap::changeTownId(uint32_t old_id, uint32_t new_id,
                              bool update_houses) {
  if (new_id == 0 || old_id == new_id) {
    return false;
  }
  Town *town = getTown(old_id);
  if (!town || getTown(new_id) != nullptr) {
    return false;
  }
  town->id = new_id;
  if (update_houses) {
    for (auto &[id, house] : houses_) {
      if (house && house->town_id == old_id) {
        house->town_id = new_id;
      }
    }
  }
  markChanged();
  return true;
}

void ChunkedMap::detachHousesFromTown(uint32_t town_id) {
  bool modified = false;
  for (auto &[id, house] : houses_) {
    if (house && house->town_id == town_id) {
      house->town_id = 0;
      modified = true;
    }
  }
  if (modified) {
    markChanged();
  }
}

size_t ChunkedMap::countHousesForTown(uint32_t town_id) const {
  size_t count = 0;
  for (const auto &[id, house] : houses_) {
    if (house && house->town_id == town_id) {
      ++count;
    }
  }
  return count;
}

std::vector<uint32_t> ChunkedMap::getHouseIdsForTown(uint32_t town_id) const {
  std::vector<uint32_t> ids;
  for (const auto &[id, house] : houses_) {
    if (house && house->town_id == town_id) {
      ids.push_back(id);
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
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
  return std::ranges::max_element(towns_, std::ranges::less{}, &Town::id)->id +
         1;
}

bool ChunkedMap::hasTownWithHouses(uint32_t town_id) const {
  return std::ranges::any_of(houses_ | std::views::values,
                             [town_id](const auto &house) {
                               return house && house->town_id == town_id;
                             });
}

// ========== Waypoints ==========

void ChunkedMap::rebuildWaypointLookup() {
  waypoint_name_lookup_.clear();
  for (size_t i = 0; i < waypoints_.size(); ++i) {
    waypoint_name_lookup_[toLowerAscii(waypoints_[i].name)] = i;
  }
}

const ChunkedMap::Waypoint *
ChunkedMap::getWaypointByName(const std::string &name) const {
  if (name.empty()) {
    return nullptr;
  }
  auto it = waypoint_name_lookup_.find(toLowerAscii(name));
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return nullptr;
  }
  return &waypoints_[it->second];
}

void ChunkedMap::addWaypoint(const std::string &name, const Position &pos) {
  upsertWaypoint(name, pos);
}

bool ChunkedMap::upsertWaypoint(const std::string &name, const Position &pos) {
  if (name.empty()) {
    return false;
  }
  const bool is_unplaced = (pos.x == 0 && pos.y == 0 && pos.z == 0);
  const bool is_placed =
      (pos.x > 0 && pos.y > 0 && pos.z >= Config::Map::MIN_FLOOR &&
       pos.z <= Config::Map::MAX_FLOOR);
  if (!is_unplaced && !is_placed) {
    return false;
  }

  const std::string key = toLowerAscii(name);
  auto it = waypoint_name_lookup_.find(key);
  if (it != waypoint_name_lookup_.end() && it->second < waypoints_.size()) {
    Waypoint &wp = waypoints_[it->second];
    wp.name = name;
    wp.position = pos;
    markChanged();
    return true;
  }

  waypoint_name_lookup_[key] = waypoints_.size();
  waypoints_.push_back({name, pos});
  markChanged();
  return true;
}

bool ChunkedMap::renameWaypoint(const std::string &old_name,
                                const std::string &new_name) {
  if (old_name.empty() || new_name.empty()) {
    return false;
  }
  const std::string old_key = toLowerAscii(old_name);
  auto it = waypoint_name_lookup_.find(old_key);
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return false;
  }
  const size_t idx = it->second;
  const std::string new_key = toLowerAscii(new_name);
  if (new_key != old_key) {
    if (waypoint_name_lookup_.contains(new_key)) {
      return false;
    }
    waypoints_[idx].name = new_name;
    rebuildWaypointLookup();
  } else {
    waypoints_[idx].name = new_name;
  }
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointAt(const Position &pos) {
  auto it = std::ranges::find(waypoints_, pos, &Waypoint::position);
  if (it == waypoints_.end()) {
    return false;
  }

  waypoints_.erase(it);
  rebuildWaypointLookup();
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointByName(const std::string &name) {
  if (name.empty()) {
    return false;
  }
  auto it = waypoint_name_lookup_.find(toLowerAscii(name));
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return false;
  }

  waypoints_.erase(waypoints_.begin() + static_cast<ptrdiff_t>(it->second));
  rebuildWaypointLookup();
  markChanged();
  return true;
}

// ========== Houses ==========

void ChunkedMap::addHouse(std::unique_ptr<House> house) {
  if (house) {
    houses_[house->id] = std::move(house);
    markChanged();
  }
}

bool ChunkedMap::removeHouse(uint32_t id) {
  if (houses_.erase(id) > 0) {
    markChanged();
    return true;
  }
  return false;
}

uint32_t ChunkedMap::allocateHouseId() const {
  uint32_t candidate = 1;
  while (houses_.contains(candidate)) {
    ++candidate;
  }
  return candidate;
}

std::vector<Position>
ChunkedMap::collectHouseTilePositions(uint32_t house_id) const {
  std::vector<Position> positions;
  const House *house = getHouse(house_id);
  if (!house) {
    return positions;
  }
  positions = house->tiles;
  if (positions.empty()) {
    forEachTile([&](const Tile *tile) {
      if (tile && tile->getHouseId() == house_id) {
        positions.push_back(tile->getPosition());
      }
    });
  }
  if (house->entry_position.x > 0 && house->entry_position.y > 0) {
    positions.push_back(house->entry_position);
  }
  std::sort(positions.begin(), positions.end(), posLess);
  positions.erase(std::unique(positions.begin(), positions.end()),
                  positions.end());
  return positions;
}

bool ChunkedMap::cleanAndRemoveHouse(uint32_t id) {
  auto it = houses_.find(id);
  if (it == houses_.end() || !it->second) {
    return false;
  }
  const House *house = it->second.get();
  const auto positions = collectHouseTilePositions(id);
  for (const Position &pos : positions) {
    if (Tile *tile = getTile(pos)) {
      if (tile->getHouseId() == id) {
        tile->setHouseId(0);
        tile->setHouseBrushId(Brushes::InvalidBrushId);
        tile->removeFlag(TileFlag::ProtectionZone);
      }
      if (tile->removeHouseExitId(id) && !tile->isHouseExit()) {
        tile->setHouseExitBrushId(Brushes::InvalidBrushId);
      }
    }
  }
  if (house->entry_position.x > 0 && house->entry_position.y > 0) {
    if (Tile *entry_tile = getTile(house->entry_position);
        entry_tile && entry_tile->removeHouseExitId(id) &&
        !entry_tile->isHouseExit()) {
      entry_tile->setHouseExitBrushId(Brushes::InvalidBrushId);
    }
  }
  houses_.erase(it);
  markChanged();
  return true;
}

bool ChunkedMap::changeHouseId(uint32_t old_id, uint32_t new_id) {
  if (new_id == 0 || old_id == new_id) {
    return false;
  }
  auto it = houses_.find(old_id);
  if (it == houses_.end() || !it->second || houses_.contains(new_id)) {
    return false;
  }
  std::unique_ptr<House> house = std::move(it->second);
  houses_.erase(it);
  house->id = new_id;

  const auto positions = house->tiles;
  if (positions.empty()) {
    forEachTileMutable([&](Tile *tile) {
      if (tile && tile->getHouseId() == old_id) {
        tile->setHouseId(new_id);
        house->addTile(tile->getPosition());
      }
    });
  } else {
    for (const Position &pos : positions) {
      if (Tile *tile = getTile(pos); tile && tile->getHouseId() == old_id) {
        tile->setHouseId(new_id);
      }
    }
  }
  if (house->entry_position.x > 0 && house->entry_position.y > 0) {
    if (Tile *entry_tile = getTile(house->entry_position);
        entry_tile && entry_tile->removeHouseExitId(old_id)) {
      entry_tile->addHouseExitId(new_id);
    }
  }
  houses_.emplace(new_id, std::move(house));
  markChanged();
  return true;
}

House *ChunkedMap::getHouse(uint32_t id) {
  auto it = houses_.find(id);
  return (it != houses_.end()) ? it->second.get() : nullptr;
}

const House *ChunkedMap::getHouse(uint32_t id) const {
  auto it = houses_.find(id);
  return (it != houses_.end()) ? it->second.get() : nullptr;
}

bool ChunkedMap::addHouseTile(uint32_t house_id, const Position &pos) {
  if (house_id == 0) return false;
  if (Tile *tile = getTile(pos);
      tile && tile->getHouseId() != 0 && tile->getHouseId() != house_id) {
    removeHouseTile(tile->getHouseId(), pos);
  }
  auto it = houses_.find(house_id);
  if (it == houses_.end() || !it->second) {
    it = houses_.emplace(house_id, std::make_unique<House>(house_id)).first;
  }
  if (it->second->addTile(pos)) {
    markChanged();
    return true;
  }
  return false;
}

bool ChunkedMap::removeHouseTile(uint32_t house_id, const Position &pos) {
  if (house_id == 0) return false;
  auto it = houses_.find(house_id);
  if (it == houses_.end() || !it->second || !it->second->removeTile(pos)) {
    return false;
  }
  markChanged();
  return true;
}

} // namespace MapEditor::Domain
