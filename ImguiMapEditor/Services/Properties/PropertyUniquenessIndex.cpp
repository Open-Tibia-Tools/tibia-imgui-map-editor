#include "Services/Properties/PropertyUniquenessIndex.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyTypes.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <utility>

namespace MapEditor::Services::Properties {

void PropertyUniquenessIndex::rebuild(const Domain::ChunkedMap &map) {
  uid_occurrences_.clear();
  tile_uids_.clear();
  map.forEachTile([this](const Domain::Tile *tile) {
    if (tile) {
      indexTile(*tile);
    }
  });
  built_ = true;
}

void PropertyUniquenessIndex::ensureBuilt(const Domain::ChunkedMap &map) {
  if (!built_) {
    rebuild(map);
  }
}

void PropertyUniquenessIndex::invalidate() noexcept {
  uid_occurrences_.clear();
  tile_uids_.clear();
  built_ = false;
}

void PropertyUniquenessIndex::onTileMutated(const Domain::ChunkedMap &map,
                                            const Domain::Position &pos) {
  if (!built_) {
    return;
  }
  removeTileEntries(pos);
  if (const Domain::Tile *tile = map.getTile(pos)) {
    indexTile(*tile);
  }
}

void PropertyUniquenessIndex::onTilesMutated(
    const Domain::ChunkedMap &map,
    std::span<const Domain::Position> positions) {
  if (!built_ || positions.empty()) {
    return;
  }
  for (const Domain::Position &pos : positions) {
    onTileMutated(map, pos);
  }
}

std::optional<Domain::Position> PropertyUniquenessIndex::findConflict(
    uint16_t uid, const Domain::Position &exclude_pos,
    uint64_t exclude_instance_id,
    std::span<const uint64_t> excluded_instance_ids) const noexcept {
  if (!built_ || uid < kMinUniqueId) {
    return std::nullopt;
  }
  const auto it = uid_occurrences_.find(uid);
  if (it == uid_occurrences_.end()) {
    return std::nullopt;
  }

  std::optional<Domain::Position> best_pos;
  for (const UidOccurrence &occ : it->second) {
    if (occ.pos == exclude_pos && occ.instance_id == exclude_instance_id) {
      continue;
    }
    if (occ.instance_id != 0u && !excluded_instance_ids.empty() &&
        std::ranges::find(excluded_instance_ids, occ.instance_id) !=
            excluded_instance_ids.end()) {
      continue;
    }
    if (!best_pos.has_value() || occ.pos < *best_pos) {
      best_pos = occ.pos;
    }
  }
  return best_pos;
}

size_t PropertyUniquenessIndex::countOccurrences(uint16_t uid) const noexcept {
  if (!built_ || uid < kMinUniqueId) {
    return 0u;
  }
  const auto it = uid_occurrences_.find(uid);
  return it != uid_occurrences_.end() ? it->second.size() : 0u;
}

std::vector<Domain::Position>
PropertyUniquenessIndex::getPositionsForUid(uint16_t uid) const {
  if (!built_ || uid < kMinUniqueId) {
    return {};
  }
  const auto it = uid_occurrences_.find(uid);
  if (it == uid_occurrences_.end() || it->second.empty()) {
    return {};
  }

  std::vector<Domain::Position> positions;
  positions.reserve(it->second.size());
  for (const UidOccurrence &occ : it->second) {
    positions.push_back(occ.pos);
  }
  return Utils::dedupeAndSortPositions(std::move(positions));
}

void PropertyUniquenessIndex::indexTile(const Domain::Tile &tile) {
  const Domain::Position &pos = tile.getPosition();
  std::vector<uint16_t> tile_uid_list;

  if (const Domain::Item *ground = tile.getGround()) {
    indexItemTree(*ground, pos, tile_uid_list);
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      indexItemTree(*item, pos, tile_uid_list);
    }
  }

  if (!tile_uid_list.empty()) {
    std::sort(tile_uid_list.begin(), tile_uid_list.end());
    tile_uid_list.erase(std::unique(tile_uid_list.begin(), tile_uid_list.end()),
                        tile_uid_list.end());
    tile_uids_.emplace(pos, std::move(tile_uid_list));
  }
}

void PropertyUniquenessIndex::indexItemTree(
    const Domain::Item &item, const Domain::Position &pos,
    std::vector<uint16_t> &tile_uid_list) {
  const uint16_t uid = item.getUniqueId();
  if (uid >= kMinUniqueId) {
    uid_occurrences_[uid].push_back(
        UidOccurrence{.pos = pos, .instance_id = item.getInstanceId()});
    tile_uid_list.push_back(uid);
  }

  if (!item.isContainer()) {
    return;
  }
  for (const auto &child : item.getContainerItems()) {
    if (child) {
      indexItemTree(*child, pos, tile_uid_list);
    }
  }
}

void PropertyUniquenessIndex::removeTileEntries(const Domain::Position &pos) {
  const auto tile_it = tile_uids_.find(pos);
  if (tile_it == tile_uids_.end()) {
    return;
  }
  for (const uint16_t uid : tile_it->second) {
    const auto occ_it = uid_occurrences_.find(uid);
    if (occ_it == uid_occurrences_.end()) {
      continue;
    }
    std::erase_if(occ_it->second,
                  [&pos](const UidOccurrence &occ) { return occ.pos == pos; });
    if (occ_it->second.empty()) {
      uid_occurrences_.erase(occ_it);
    }
  }
  tile_uids_.erase(tile_it);
}

} // namespace MapEditor::Services::Properties
