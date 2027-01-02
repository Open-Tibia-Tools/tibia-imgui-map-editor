#pragma once

#include "House.h"
#include "Position.h"
#include "SpawnOpaqueXml.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {

/**
 * Owns map-level named/indexed domain entities: towns, waypoints (with name
 * lookup index), houses, and opaque spawn XML sidecar data.
 */
class MapEntityRegistry {
public:
  struct Town {
    uint32_t id;
    std::string name;
    Position temple_position;
  };

  struct Waypoint {
    std::string name;
    Position position;
  };

  MapEntityRegistry() = default;
  ~MapEntityRegistry() = default;
  MapEntityRegistry(const MapEntityRegistry &) = delete;
  MapEntityRegistry &operator=(const MapEntityRegistry &) = delete;
  MapEntityRegistry(MapEntityRegistry &&) = default;
  MapEntityRegistry &operator=(MapEntityRegistry &&) = default;

  void clear();
  [[nodiscard]] MapEntityRegistry clone() const;

  // ========== Towns ==========

  void addTown(uint32_t id, const std::string &name,
               const Position &temple_pos);
  [[nodiscard]] bool removeTown(uint32_t id);
  [[nodiscard]] bool updateTown(uint32_t id, const std::string &name,
                                const Position &temple);
  [[nodiscard]] bool changeTownId(uint32_t old_id, uint32_t new_id,
                                  bool update_houses);
  [[nodiscard]] bool detachHousesFromTown(uint32_t town_id);
  [[nodiscard]] size_t countHousesForTown(uint32_t town_id) const;
  [[nodiscard]] std::vector<uint32_t> getHouseIdsForTown(uint32_t town_id) const;
  [[nodiscard]] Town *getMutableTown(uint32_t id);
  [[nodiscard]] const Town *getTown(uint32_t id) const;
  [[nodiscard]] uint32_t getNextTownId() const;
  [[nodiscard]] const std::vector<Town> &getTowns() const noexcept {
    return towns_;
  }

  // ========== Waypoints ==========

  [[nodiscard]] bool upsertWaypoint(const std::string &name,
                                    const Position &pos);
  [[nodiscard]] bool renameWaypoint(const std::string &old_name,
                                    const std::string &new_name);
  [[nodiscard]] bool removeWaypointAt(const Position &pos);
  [[nodiscard]] bool removeWaypointByName(const std::string &name);
  [[nodiscard]] const std::vector<Waypoint> &getWaypoints() const noexcept {
    return waypoints_;
  }
  [[nodiscard]] const Waypoint *getWaypointAt(const Position &pos) const;
  [[nodiscard]] const Waypoint *getWaypointByName(const std::string &name) const;

  // ========== Houses ==========

  [[nodiscard]] bool addHouse(std::unique_ptr<House> house);
  [[nodiscard]] bool removeHouse(uint32_t id);
  [[nodiscard]] std::unique_ptr<House> extractHouse(uint32_t id);
  [[nodiscard]] uint32_t allocateHouseId() const;
  [[nodiscard]] House *getMutableHouse(uint32_t id);
  [[nodiscard]] const House *getHouse(uint32_t id) const;
  [[nodiscard]] bool addHouseTile(uint32_t house_id, const Position &pos);
  [[nodiscard]] bool removeHouseTile(uint32_t house_id, const Position &pos);
  [[nodiscard]] const std::unordered_map<uint32_t, std::unique_ptr<House>> &
  getHouses() const noexcept {
    return houses_;
  }

  [[nodiscard]] uint64_t getHousesEpoch() const noexcept {
    return houses_epoch_;
  }
  [[nodiscard]] uint64_t getTownsEpoch() const noexcept {
    return towns_epoch_;
  }
  [[nodiscard]] uint64_t getWaypointsEpoch() const noexcept {
    return waypoints_epoch_;
  }

  // ========== Opaque Spawn XML ==========

  [[nodiscard]] const OpaqueSpawnXmlStore &getOpaqueSpawnXml() const noexcept {
    return opaque_spawn_xml_;
  }
  [[nodiscard]] OpaqueSpawnXmlStore &mutableOpaqueSpawnXml() noexcept {
    return opaque_spawn_xml_;
  }

private:
  void rebuildWaypointLookup();

  std::vector<Town> towns_;
  std::vector<Waypoint> waypoints_;
  std::unordered_map<std::string, size_t> waypoint_name_lookup_;
  std::unordered_map<uint32_t, std::unique_ptr<House>> houses_;
  uint64_t houses_epoch_ = 1u;
  uint64_t towns_epoch_ = 1u;
  uint64_t waypoints_epoch_ = 1u;
  OpaqueSpawnXmlStore opaque_spawn_xml_;
};

} // namespace MapEditor::Domain
