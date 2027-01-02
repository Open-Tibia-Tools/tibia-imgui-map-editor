#include "ChunkedMap.h"

#include "Core/BrushId.h"
#include "Domain/FormatRules.h"
#include <algorithm>
#include <atomic>
#include <utility>

namespace MapEditor {
namespace Domain {

uint64_t ChunkedMap::allocateInstanceId() noexcept {
  static std::atomic<uint64_t> next_id{1u};
  return next_id.fetch_add(1u, std::memory_order_relaxed);
}

// ========== Tile & Chunk Access ==========

Tile *ChunkedMap::getTile(int32_t x, int32_t y, int16_t z) const {
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr : floors_[z].getTile(x, y);
}

Tile *ChunkedMap::getTile(const Position &pos) const {
  return getTile(pos.x, pos.y, pos.z);
}

Tile *ChunkedMap::getOrCreateTile(int32_t x, int32_t y, int16_t z) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) return nullptr;
  if (Tile *existing = floors_[z].getTile(x, y)) {
    return existing;
  }
  Tile *tile = floors_[z].getOrCreateTile(x, y);
  if (tile) {
    tile->setPosition(Position(x, y, z));
    tile->assignEntityEpoch(allocateTileEpoch());
  }
  return tile;
}

Tile *ChunkedMap::getOrCreateTile(const Position &pos) {
  return getOrCreateTile(pos.x, pos.y, pos.z);
}

void ChunkedMap::insertOrMergeChunk(int32_t chunk_x, int32_t chunk_y, int16_t z,
                                    std::unique_ptr<Chunk> chunk) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) return;
  if (chunk) {
    chunk->forEachTileMutable([this](Tile *tile) {
      if (tile) {
        tile->assignEntityEpoch(allocateTileEpoch());
      }
    });
  }
  floors_[z].insertOrMergeChunk(chunk_x, chunk_y, std::move(chunk));
}

void ChunkedMap::insertPreStampedChunk(int32_t chunk_x, int32_t chunk_y,
                                       int16_t z,
                                       std::unique_ptr<Chunk> chunk) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) return;
  floors_[z].insertOrMergeChunk(chunk_x, chunk_y, std::move(chunk));
}

void ChunkedMap::setTile(int32_t x, int32_t y, int16_t z,
                         std::unique_ptr<Tile> tile) {
  if (z < FLOOR_MIN || z > FLOOR_MAX) return;
  if (tile) {
    tile->setPosition(Position(x, y, z));
    tile->assignEntityEpoch(allocateTileEpoch());
  }
  floors_[z].setTile(x, y, std::move(tile));
}

void ChunkedMap::setTile(const Position &pos, std::unique_ptr<Tile> tile) {
  setTile(pos.x, pos.y, pos.z, std::move(tile));
}

std::unique_ptr<Tile> ChunkedMap::removeTile(int32_t x, int32_t y, int16_t z) {
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr
                                          : floors_[z].removeTile(x, y);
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
  if (floor < FLOOR_MIN || floor > FLOOR_MAX) return;
  floors_[floor].getChunksInRegion(min_x, min_y, max_x, max_y, out_result);
}

Chunk *ChunkedMap::getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z) {
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr
                                          : floors_[z].getChunk(chunk_x, chunk_y);
}

const Chunk *ChunkedMap::getChunk(int32_t chunk_x, int32_t chunk_y,
                                  int16_t z) const {
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr
                                          : floors_[z].getChunk(chunk_x, chunk_y);
}

std::vector<ChunkCoord> ChunkedMap::collectNonEmptyChunkCoords() const {
  std::vector<ChunkCoord> chunks;
  forEachChunk([&](const Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) {
      return;
    }
    chunks.push_back(ChunkCoord{
        floorDivChunk(chunk->world_x),
        floorDivChunk(chunk->world_y),
        z,
    });
  });
  return chunks;
}

const FloorSpawnSummary &ChunkedMap::getFloorSpawnSummary(int16_t floor) const {
  static const FloorSpawnSummary kEmpty{};
  return (floor < FLOOR_MIN || floor > FLOOR_MAX)
             ? kEmpty
             : floors_[floor].getSpawnSummary();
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

// ========== Management ==========

void ChunkedMap::clear() {
  instance_id_ = allocateInstanceId();
  for (auto &floor : floors_) {
    floor.clear();
  }

  width_ = 0;
  height_ = 0;
  descriptions_.clear();
  filename_.clear();
  name_.clear();
  spawn_file_.clear();
  monster_file_.clear();
  npc_file_.clear();
  house_file_.clear();
  zone_file_.clear();
  waypoint_file_.clear();
  client_version_ = 0;
  zones_.clear();
  format_profile_ = {};
  entities_.clear();
  version_ = {};
  has_changes_ = false;
}

std::unique_ptr<ChunkedMap> ChunkedMap::clone() const {
  auto cloned = std::make_unique<ChunkedMap>();

  cloned->width_ = width_;
  cloned->height_ = height_;
  cloned->descriptions_ = descriptions_;
  cloned->filename_ = filename_;
  cloned->name_ = name_;
  cloned->spawn_file_ = spawn_file_;
  cloned->monster_file_ = monster_file_;
  cloned->npc_file_ = npc_file_;
  cloned->house_file_ = house_file_;
  cloned->zone_file_ = zone_file_;
  cloned->waypoint_file_ = waypoint_file_;
  cloned->client_version_ = client_version_;
  cloned->version_ = version_;
  cloned->format_profile_ = format_profile_;
  cloned->zones_ = zones_.clone();
  cloned->entities_ = entities_.clone();

  for (int16_t z = FLOOR_MIN; z <= FLOOR_MAX; ++z) {
    floors_[z].forEachTile([&](const Tile *tile) {
      if (tile) {
        auto cloned_tile = tile->clone();
        cloned->setTile(tile->getPosition(), std::move(cloned_tile));
      }
    });
  }

  cloned->has_changes_ = false;
  return cloned;
}

// ========== Metadata ==========

void ChunkedMap::setSize(uint16_t width, uint16_t height) {
  width_ = width;
  height_ = height;
  markChanged();
}

const std::string &ChunkedMap::getDescription() const {
  static const std::string empty;
  return descriptions_.empty() ? empty : descriptions_.front();
}

void ChunkedMap::setDescription(const std::string &description) {
  descriptions_.clear();
  if (!description.empty()) {
    descriptions_.push_back(description);
  }
  markChanged();
}

void ChunkedMap::addDescription(const std::string &description) {
  if (!description.empty()) {
    descriptions_.push_back(description);
    markChanged();
  }
}

void ChunkedMap::setDescriptions(std::vector<std::string> descriptions) {
  descriptions_ = std::move(descriptions);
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
  if (client_version >= 1200u) {
    createNew(width, height, client_version,
              toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "");
  } else if (client_version > 0u && client_version < 810u) {
    createNew(width, height, client_version,
              toRawOtbmVersion(OtbmVersion::V3), 2u, 7u, "");
  } else {
    createNew(width, height, client_version,
              toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "");
  }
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
  const OtbmVersion parsed_ver = otbmVersionFromRaw(otbm_version);
  const bool is_canary_default = (parsed_ver == OtbmVersion::V5);
  ClientTemplate synthetic_tpl{};
  synthetic_tpl.version = client_version;
  synthetic_tpl.data_source =
      is_canary_default ? ItemDataSource::Protobuf : ItemDataSource::OTB;
  synthetic_tpl.otbm_versions = {otbm_version};
  format_profile_ = resolveDefaultMapFormatProfile(synthetic_tpl);
  format_profile_.otbm_version = parsed_ver;
  descriptions_.clear();
  if (!description.empty()) {
    descriptions_.push_back(description);
  }
  name_ = "New Map";
  has_changes_ = true;
}

// ========== Zones (delegated to MapZoneFacade) ==========

void ChunkedMap::setZoneStore(std::unique_ptr<IZoneStore> store) {
  zones_.setStore(std::move(store), format_profile_);
  markChanged();
}

void ChunkedMap::ensureZoneStoreForProfile(const ZoneStoreFactory &factory) {
  zones_.ensureStoreForProfile(format_profile_, factory);
}

CanaryZoneStore *ChunkedMap::getCanaryZoneStore() noexcept {
  return zones_.getCanaryStore();
}

const CanaryZoneStore *ChunkedMap::getCanaryZoneStore() const noexcept {
  return zones_.getCanaryStore();
}

TfsZoneStore *ChunkedMap::getTfsZoneStore() noexcept {
  return zones_.getTfsStore();
}

const TfsZoneStore *ChunkedMap::getTfsZoneStore() const noexcept {
  return zones_.getTfsStore();
}

void ChunkedMap::addZone(uint16_t id, const std::string &name) {
  if (zones_.addZone(id, name, format_profile_)) {
    markChanged();
  }
}

void ChunkedMap::removeZone(uint16_t id) {
  if (zones_.removeZone(id)) {
    markChanged();
  }
}

std::string ChunkedMap::getZoneName(uint16_t id) const {
  return zones_.getZoneName(id);
}

const std::unordered_map<uint16_t, std::string> &ChunkedMap::getZones() const {
  return zones_.getZones();
}

// ========== Towns & Waypoints (delegated to MapEntityRegistry) ==========

void ChunkedMap::addTown(uint32_t id, const std::string &name,
                         const Position &temple_pos) {
  entities_.addTown(id, name, temple_pos);
  markChanged();
}

void ChunkedMap::removeTown(uint32_t id) {
  if (entities_.removeTown(id)) {
    markChanged();
  }
}

void ChunkedMap::updateTown(uint32_t id, const std::string &name,
                            const Position &temple) {
  if (entities_.updateTown(id, name, temple)) {
    markChanged();
  }
}

bool ChunkedMap::changeTownId(uint32_t old_id, uint32_t new_id,
                              bool update_houses) {
  if (!entities_.changeTownId(old_id, new_id, update_houses)) {
    return false;
  }
  markChanged();
  return true;
}

void ChunkedMap::detachHousesFromTown(uint32_t town_id) {
  if (entities_.detachHousesFromTown(town_id)) {
    markChanged();
  }
}

size_t ChunkedMap::countHousesForTown(uint32_t town_id) const {
  return entities_.countHousesForTown(town_id);
}

std::vector<uint32_t> ChunkedMap::getHouseIdsForTown(uint32_t town_id) const {
  return entities_.getHouseIdsForTown(town_id);
}

ChunkedMap::Town *ChunkedMap::getMutableTown(uint32_t id) {
  return entities_.getMutableTown(id);
}

const ChunkedMap::Town *ChunkedMap::getTown(uint32_t id) const {
  return entities_.getTown(id);
}

uint32_t ChunkedMap::getNextTownId() const {
  return entities_.getNextTownId();
}

const ChunkedMap::Waypoint *
ChunkedMap::getWaypointByName(const std::string &name) const {
  return entities_.getWaypointByName(name);
}

void ChunkedMap::addWaypoint(const std::string &name, const Position &pos) {
  (void)upsertWaypoint(name, pos);
}

bool ChunkedMap::upsertWaypoint(const std::string &name, const Position &pos) {
  if (!entities_.upsertWaypoint(name, pos)) {
    return false;
  }
  markChanged();
  return true;
}

bool ChunkedMap::renameWaypoint(const std::string &old_name,
                                const std::string &new_name) {
  if (!entities_.renameWaypoint(old_name, new_name)) {
    return false;
  }
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointAt(const Position &pos) {
  if (!entities_.removeWaypointAt(pos)) {
    return false;
  }
  markChanged();
  return true;
}

bool ChunkedMap::removeWaypointByName(const std::string &name) {
  if (!entities_.removeWaypointByName(name)) {
    return false;
  }
  markChanged();
  return true;
}

// ========== Houses ==========

void ChunkedMap::addHouse(std::unique_ptr<House> house) {
  if (entities_.addHouse(std::move(house))) {
    markChanged();
  }
}

bool ChunkedMap::removeHouse(uint32_t id) {
  if (!entities_.removeHouse(id)) {
    return false;
  }
  markChanged();
  return true;
}

uint32_t ChunkedMap::allocateHouseId() const {
  return entities_.allocateHouseId();
}

House *ChunkedMap::getMutableHouse(uint32_t id) {
  return entities_.getMutableHouse(id);
}

const House *ChunkedMap::getHouse(uint32_t id) const {
  return entities_.getHouse(id);
}

std::vector<Position>
ChunkedMap::collectHouseTilePositions(uint32_t house_id) const {
  std::vector<Position> positions;
  const House *house = entities_.getHouse(house_id);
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
  if (house->entry_position.isPositive()) {
    positions.push_back(house->entry_position);
  }
  std::sort(positions.begin(), positions.end());
  positions.erase(std::unique(positions.begin(), positions.end()),
                  positions.end());
  return positions;
}

bool ChunkedMap::cleanAndRemoveHouse(uint32_t id) {
  const House *house = entities_.getHouse(id);
  if (!house) {
    return false;
  }
  const Position entry_position = house->entry_position;
  const auto positions = collectHouseTilePositions(id);
  for (const Position &pos : positions) {
    if (Tile *tile = getTile(pos)) {
      if (tile->getHouseId() == id) {
        tile->setHouseId(0);
        tile->setHouseBrushId(Core::InvalidBrushId);
        tile->removeFlag(TileFlag::ProtectionZone);
      }
      if (tile->removeHouseExitId(id) && !tile->isHouseExit()) {
        tile->setHouseExitBrushId(Core::InvalidBrushId);
      }
    }
  }
  if (entry_position.isPositive()) {
    if (Tile *entry_tile = getTile(entry_position);
        entry_tile && entry_tile->removeHouseExitId(id) &&
        !entry_tile->isHouseExit()) {
      entry_tile->setHouseExitBrushId(Core::InvalidBrushId);
    }
  }
  (void)entities_.removeHouse(id);
  markChanged();
  return true;
}

bool ChunkedMap::changeHouseId(uint32_t old_id, uint32_t new_id) {
  if (new_id == 0 || old_id == new_id ||
      entities_.getHouse(old_id) == nullptr ||
      entities_.getHouses().contains(new_id)) {
    return false;
  }
  std::unique_ptr<House> house = entities_.extractHouse(old_id);
  if (!house) {
    return false;
  }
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
  if (house->entry_position.isPositive()) {
    if (Tile *entry_tile = getTile(house->entry_position);
        entry_tile && entry_tile->removeHouseExitId(old_id)) {
      entry_tile->addHouseExitId(new_id);
    }
  }
  (void)entities_.addHouse(std::move(house));
  markChanged();
  return true;
}

bool ChunkedMap::addHouseTile(uint32_t house_id, const Position &pos) {
  if (house_id == 0) {
    return false;
  }
  if (Tile *tile = getTile(pos);
      tile && tile->getHouseId() != 0 && tile->getHouseId() != house_id) {
    removeHouseTile(tile->getHouseId(), pos);
  }
  if (entities_.addHouseTile(house_id, pos)) {
    markChanged();
    return true;
  }
  return false;
}

bool ChunkedMap::removeHouseTile(uint32_t house_id, const Position &pos) {
  if (!entities_.removeHouseTile(house_id, pos)) {
    return false;
  }
  markChanged();
  return true;
}

} // namespace Domain
} // namespace MapEditor
