#include "MapEntityRegistry.h"

#include "Core/Config.h"
#include <algorithm>
#include <cstddef>
#include <functional>
#include <ranges>
#include <utility>

namespace MapEditor::Domain {

void MapEntityRegistry::clear() {
  if (!towns_.empty()) {
    towns_.clear();
    ++towns_epoch_;
  }
  if (!waypoints_.empty() || !waypoint_name_lookup_.empty()) {
    waypoints_.clear();
    waypoint_name_lookup_.clear();
    ++waypoints_epoch_;
  }
  if (!houses_.empty()) {
    houses_.clear();
    ++houses_epoch_;
  }
  opaque_spawn_xml_.clear();
}

MapEntityRegistry MapEntityRegistry::clone() const {
  MapEntityRegistry cloned;
  cloned.towns_ = towns_;
  cloned.waypoints_ = waypoints_;
  cloned.waypoint_name_lookup_ = waypoint_name_lookup_;
  cloned.opaque_spawn_xml_ = opaque_spawn_xml_;
  cloned.houses_.reserve(houses_.size());
  for (const auto &[id, house] : houses_) {
    if (house) {
      cloned.houses_.emplace(id, std::make_unique<House>(*house));
    }
  }
  return cloned;
}

// ========== Towns ==========

void MapEntityRegistry::addTown(uint32_t id, const std::string &name,
                                const Position &temple_pos) {
  towns_.push_back({id, name, temple_pos});
  ++towns_epoch_;
}

bool MapEntityRegistry::removeTown(uint32_t id) {
  const bool removed =
      std::erase_if(towns_, [id](const Town &t) { return t.id == id; }) > 0;
  if (removed) {
    ++towns_epoch_;
  }
  return removed;
}

bool MapEntityRegistry::updateTown(uint32_t id, const std::string &name,
                                   const Position &temple) {
  auto it = std::ranges::find(towns_, id, &Town::id);
  if (it == towns_.end()) {
    return false;
  }
  it->name = name;
  it->temple_position = temple;
  ++towns_epoch_;
  return true;
}

bool MapEntityRegistry::changeTownId(uint32_t old_id, uint32_t new_id,
                                     bool update_houses) {
  if (new_id == 0 || old_id == new_id) {
    return false;
  }
  if (getTown(new_id) != nullptr) {
    return false;
  }
  Town *town = getMutableTown(old_id);
  if (!town) {
    return false;
  }
  town->id = new_id;
  if (update_houses) {
    bool any_house = false;
    for (auto &entry : houses_) {
      if (entry.second && entry.second->town_id == old_id) {
        entry.second->town_id = new_id;
        any_house = true;
      }
    }
    if (any_house) {
      ++houses_epoch_;
    }
  }
  return true;
}

bool MapEntityRegistry::detachHousesFromTown(uint32_t town_id) {
  bool modified = false;
  for (auto &entry : houses_) {
    if (entry.second && entry.second->town_id == town_id) {
      entry.second->town_id = 0;
      modified = true;
    }
  }
  if (modified) {
    ++houses_epoch_;
  }
  return modified;
}

size_t MapEntityRegistry::countHousesForTown(uint32_t town_id) const {
  size_t count = 0;
  for (const auto &entry : houses_) {
    if (entry.second && entry.second->town_id == town_id) {
      ++count;
    }
  }
  return count;
}

std::vector<uint32_t>
MapEntityRegistry::getHouseIdsForTown(uint32_t town_id) const {
  std::vector<uint32_t> ids;
  for (const auto &[id, house] : houses_) {
    if (house && house->town_id == town_id) {
      ids.push_back(id);
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

MapEntityRegistry::Town *MapEntityRegistry::getMutableTown(uint32_t id) {
  auto it = std::ranges::find(towns_, id, &Town::id);
  if (it == towns_.end()) {
    return nullptr;
  }
  ++towns_epoch_;
  return &(*it);
}

const MapEntityRegistry::Town *MapEntityRegistry::getTown(uint32_t id) const {
  auto it = std::ranges::find(towns_, id, &Town::id);
  return (it != towns_.end()) ? &(*it) : nullptr;
}

uint32_t MapEntityRegistry::getNextTownId() const {
  if (towns_.empty()) {
    return 1;
  }
  return std::ranges::max_element(towns_, std::ranges::less{}, &Town::id)->id +
         1;
}

// ========== Waypoints ==========

void MapEntityRegistry::rebuildWaypointLookup() {
  waypoint_name_lookup_.clear();
  for (size_t i = 0; i < waypoints_.size(); ++i) {
    waypoint_name_lookup_[waypoints_[i].name] = i;
  }
}

const MapEntityRegistry::Waypoint *
MapEntityRegistry::getWaypointAt(const Position &pos) const {
  auto it = std::ranges::find(waypoints_, pos, &Waypoint::position);
  return (it != waypoints_.end()) ? &(*it) : nullptr;
}

const MapEntityRegistry::Waypoint *
MapEntityRegistry::getWaypointByName(const std::string &name) const {
  if (name.empty()) {
    return nullptr;
  }
  auto it = waypoint_name_lookup_.find(name);
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return nullptr;
  }
  return &waypoints_[it->second];
}

bool MapEntityRegistry::upsertWaypoint(const std::string &name,
                                       const Position &pos) {
  if (name.empty()) {
    return false;
  }
  const bool is_unplaced = (pos.x == 0 && pos.y == 0 && pos.z == 0);
  const bool is_placed =
      (pos.isPositive() && pos.z >= Config::Map::MIN_FLOOR &&
       pos.z <= Config::Map::MAX_FLOOR);
  if (!is_unplaced && !is_placed) {
    return false;
  }

  auto it = waypoint_name_lookup_.find(name);
  if (it != waypoint_name_lookup_.end() && it->second < waypoints_.size()) {
    Waypoint &wp = waypoints_[it->second];
    wp.name = name;
    wp.position = pos;
    ++waypoints_epoch_;
    return true;
  }

  waypoint_name_lookup_[name] = waypoints_.size();
  waypoints_.push_back({name, pos});
  ++waypoints_epoch_;
  return true;
}

bool MapEntityRegistry::renameWaypoint(const std::string &old_name,
                                       const std::string &new_name) {
  if (old_name.empty() || new_name.empty()) {
    return false;
  }
  auto it = waypoint_name_lookup_.find(old_name);
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return false;
  }
  const size_t idx = it->second;
  if (new_name != old_name) {
    if (waypoint_name_lookup_.contains(new_name)) {
      return false;
    }
    waypoints_[idx].name = new_name;
    rebuildWaypointLookup();
    ++waypoints_epoch_;
  } else {
    waypoints_[idx].name = new_name;
  }
  return true;
}

bool MapEntityRegistry::removeWaypointAt(const Position &pos) {
  auto it = std::ranges::find(waypoints_, pos, &Waypoint::position);
  if (it == waypoints_.end()) {
    return false;
  }
  waypoints_.erase(it);
  rebuildWaypointLookup();
  ++waypoints_epoch_;
  return true;
}

bool MapEntityRegistry::removeWaypointByName(const std::string &name) {
  if (name.empty()) {
    return false;
  }
  auto it = waypoint_name_lookup_.find(name);
  if (it == waypoint_name_lookup_.end() || it->second >= waypoints_.size()) {
    return false;
  }
  waypoints_.erase(waypoints_.begin() + static_cast<std::ptrdiff_t>(it->second));
  rebuildWaypointLookup();
  ++waypoints_epoch_;
  return true;
}

// ========== Houses ==========

bool MapEntityRegistry::addHouse(std::unique_ptr<House> house) {
  if (!house) {
    return false;
  }
  houses_[house->id] = std::move(house);
  ++houses_epoch_;
  return true;
}

bool MapEntityRegistry::removeHouse(uint32_t id) {
  const bool removed = houses_.erase(id) > 0;
  if (removed) {
    ++houses_epoch_;
  }
  return removed;
}

std::unique_ptr<House> MapEntityRegistry::extractHouse(uint32_t id) {
  auto it = houses_.find(id);
  if (it == houses_.end()) {
    return nullptr;
  }
  std::unique_ptr<House> house = std::move(it->second);
  houses_.erase(it);
  ++houses_epoch_;
  return house;
}

uint32_t MapEntityRegistry::allocateHouseId() const {
  uint32_t candidate = 1;
  while (houses_.contains(candidate)) {
    ++candidate;
  }
  return candidate;
}

House *MapEntityRegistry::getMutableHouse(uint32_t id) {
  auto it = houses_.find(id);
  if (it == houses_.end() || !it->second) {
    return nullptr;
  }
  ++houses_epoch_;
  return it->second.get();
}

const House *MapEntityRegistry::getHouse(uint32_t id) const {
  auto it = houses_.find(id);
  return (it != houses_.end()) ? it->second.get() : nullptr;
}

bool MapEntityRegistry::addHouseTile(uint32_t house_id, const Position &pos) {
  if (house_id == 0) {
    return false;
  }
  auto it = houses_.find(house_id);
  if (it == houses_.end() || !it->second) {
    it = houses_.emplace(house_id, std::make_unique<House>(house_id)).first;
  }
  if (!it->second->addTile(pos)) {
    return false;
  }
  ++houses_epoch_;
  return true;
}

bool MapEntityRegistry::removeHouseTile(uint32_t house_id,
                                        const Position &pos) {
  if (house_id == 0) {
    return false;
  }
  auto it = houses_.find(house_id);
  if (it == houses_.end() || !it->second || !it->second->removeTile(pos)) {
    return false;
  }
  ++houses_epoch_;
  return true;
}

} // namespace MapEditor::Domain
