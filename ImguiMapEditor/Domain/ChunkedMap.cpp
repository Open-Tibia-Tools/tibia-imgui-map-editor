#include "ChunkedMap.h"
#include "Domain/FormatRules.h"
#include <algorithm>
#include <atomic>
#include <limits>
#include <ranges>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Domain {

uint64_t ChunkedMap::allocateInstanceId() noexcept {
  static std::atomic<uint64_t> next_id{1u};
  return next_id.fetch_add(1u, std::memory_order_relaxed);
}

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
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr : floors_[z].removeTile(x, y);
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

const Chunk *ChunkedMap::getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z) const {
  return (z < FLOOR_MIN || z > FLOOR_MAX) ? nullptr : floors_[z].getChunk(chunk_x, chunk_y);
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

void ChunkedMap::clear() {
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
  zone_store_.reset();
  format_profile_ = {};
  opaque_spawn_xml_.clear();
  towns_.clear();
  waypoints_.clear();
  waypoint_name_lookup_.clear();
  houses_.clear();
  version_ = {};
  has_changes_ = false;
}

std::unique_ptr<ChunkedMap> ChunkedMap::clone() const {
  auto cloned = std::make_unique<ChunkedMap>();

  // Copy metadata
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
  cloned->opaque_spawn_xml_ = opaque_spawn_xml_;
  cloned->zone_store_ = zone_store_ ? zone_store_->clone() : nullptr;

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
  cloned->waypoint_name_lookup_ = waypoint_name_lookup_;

  // Deep copy houses
  for (const auto &[id, house] : houses_) {
    if (house) {
      auto cloned_house = std::make_unique<House>(house->id);
      cloned_house->name = house->name;
      cloned_house->town_id = house->town_id;
      cloned_house->rent = house->rent;
      cloned_house->entry_position = house->entry_position;
      cloned_house->is_guildhall = house->is_guildhall;
      cloned_house->client_id = house->client_id;
      cloned_house->beds = house->beds;
      cloned_house->tiles = house->tiles;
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

} // namespace Domain
} // namespace MapEditor
