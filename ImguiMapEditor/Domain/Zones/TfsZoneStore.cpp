#include "TfsZoneStore.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <string>
#include <unordered_set>

namespace MapEditor::Domain {

namespace {

std::string formatZoneIdLabel(std::span<const uint16_t> ids) {
  std::string out = "zone id: ";
  for (size_t i = 0; i < ids.size(); ++i) {
    if (i > 0) {
      out.push_back('/');
    }
    out += std::to_string(ids[i]);
  }
  return out;
}

} // namespace

void TfsZoneDelta::applyUndo(IZoneStore &store) const {
  if (store.systemId() != ZoneSystems::kTfs) {
    return;
  }
  auto &tfs = static_cast<TfsZoneStore &>(store);
  for (const auto &c : tile_changes_) {
    tfs.setZoneIds(c.pos, c.before);
  }
}

void TfsZoneDelta::applyRedo(IZoneStore &store) const {
  if (store.systemId() != ZoneSystems::kTfs) {
    return;
  }
  auto &tfs = static_cast<TfsZoneStore &>(store);
  for (const auto &c : tile_changes_) {
    tfs.setZoneIds(c.pos, c.after);
  }
}

size_t TfsZoneDelta::memsize() const noexcept {
  size_t total = sizeof(*this);
  for (const auto &c : tile_changes_) {
    total += c.memsize();
  }
  return total;
}

void TfsZoneDelta::appendAffectedPositions(std::vector<Position> &out) const {
  for (const auto &c : tile_changes_) {
    out.push_back(c.pos);
  }
}

std::unique_ptr<IZoneStore> TfsZoneStore::clone() const {
  auto copy = std::make_unique<TfsZoneStore>();
  copy->index_ = index_;
  return copy;
}

bool TfsZoneStore::addZoneId(const Position &pos, uint16_t zone_id) {
  return index_.addZoneId(pos, zone_id);
}

bool TfsZoneStore::removeZoneId(const Position &pos, uint16_t zone_id) {
  return index_.removeZoneId(pos, zone_id);
}

bool TfsZoneStore::setZoneIds(const Position &pos,
                              std::span<const uint16_t> zone_ids) {
  return index_.setZoneIds(pos, zone_ids);
}

bool TfsZoneStore::clearTile(const Position &pos) {
  return index_.clearTile(pos);
}

bool TfsZoneStore::hasZoneId(const Position &pos,
                             uint16_t zone_id) const noexcept {
  return index_.hasZoneId(pos, zone_id);
}

const std::vector<uint16_t> &
TfsZoneStore::getZoneIds(const Position &pos) const noexcept {
  return index_.getZoneIds(pos);
}

const std::set<Position> &
TfsZoneStore::getPositionsForZone(uint16_t zone_id) const noexcept {
  return index_.getPositionsForZone(zone_id);
}

const std::vector<CachedZoneCluster> &
TfsZoneStore::getClustersForZone(uint16_t zone_id) const {
  return index_.getClustersForZone(zone_id);
}

size_t TfsZoneStore::removeZoneFromAllTiles(uint16_t zone_id) {
  return index_.removeZoneFromAllTiles(zone_id);
}

size_t TfsZoneStore::getTileCount(uint16_t zone_id) const noexcept {
  return index_.getTileCount(zone_id);
}

std::vector<uint16_t> TfsZoneStore::getUsedZoneIds() const {
  return index_.getUsedZoneIds();
}

std::unique_ptr<IZoneClipboardPayload>
TfsZoneStore::extractClipboardPayload(std::span<const Position> positions,
                                      const Position &origin) const {
  auto entries = index_.extractRelative(positions, origin);
  if (entries.empty()) {
    return nullptr;
  }
  return std::make_unique<TfsZoneClipboardPayload>(std::move(entries));
}

bool TfsZoneStore::applyClipboardPayload(const IZoneClipboardPayload &payload,
                                         const Position &target_origin,
                                         bool replace_existing) {
  return applyClipboardPayload(payload, target_origin, replace_existing, 65535,
                               65535);
}

bool TfsZoneStore::applyClipboardPayload(const IZoneClipboardPayload &payload,
                                         const Position &target_origin,
                                         bool replace_existing,
                                         int32_t max_x, int32_t max_y) {
  if (payload.systemId() != ZoneSystems::kTfs) {
    return false;
  }
  const auto &tfs_payload = static_cast<const TfsZoneClipboardPayload &>(payload);
  return index_.applyRelative(tfs_payload.entries(), target_origin,
                              replace_existing, max_x, max_y);
}

size_t TfsZoneStore::applyClipboardPayloadCounted(
    const IZoneClipboardPayload &payload, const Position &target_origin,
    bool replace_existing, int32_t max_x, int32_t max_y) {
  if (payload.systemId() != ZoneSystems::kTfs) {
    return 0u;
  }
  size_t mutated_tiles = 0u;
  const auto &tfs_payload = static_cast<const TfsZoneClipboardPayload &>(payload);
  (void)index_.applyRelative(tfs_payload.entries(), target_origin,
                             replace_existing, max_x, max_y, &mutated_tiles);
  return mutated_tiles;
}

void TfsZoneStore::clearPositions(std::span<const Position> positions) {
  index_.clearPositions(positions);
}

size_t TfsZoneStore::cleanInvalidEntries(const ChunkedMap &map) {
  std::vector<Position> groundless_positions;
  for (const auto &[pos, ids] : index_.allTileZones()) {
    (void)ids;
    const Tile *tile = map.getTile(pos);
    if (!tile || !tile->hasGround()) {
      groundless_positions.push_back(pos);
    }
  }
  size_t removed = 0;
  for (const Position &pos : groundless_positions) {
    const size_t count = index_.getZoneIds(pos).size();
    if (index_.clearTile(pos)) {
      removed += count;
    }
  }
  return removed;
}

void TfsZoneStore::beginHistoryRecording() {
  recording_ = true;
  recorded_positions_.clear();
}

void TfsZoneStore::recordPositionsBefore(std::span<const Position> positions) {
  if (!recording_) {
    return;
  }
  for (const Position &pos : positions) {
    if (!recorded_positions_.contains(pos)) {
      recorded_positions_.emplace(pos, index_.getZoneIds(pos));
    }
  }
}

std::unique_ptr<IZoneDelta> TfsZoneStore::finishHistoryRecording() {
  if (!recording_) {
    return nullptr;
  }
  recording_ = false;
  std::vector<TileZoneChange> changes;
  for (auto &[pos, before] : recorded_positions_) {
    const auto &after = index_.getZoneIds(pos);
    if (before != after) {
      changes.push_back(TileZoneChange{pos, std::move(before), after});
    }
  }
  recorded_positions_.clear();
  if (changes.empty()) {
    return nullptr;
  }
  return std::make_unique<TfsZoneDelta>(std::move(changes));
}

void TfsZoneStore::cancelHistoryRecording() {
  recording_ = false;
  recorded_positions_.clear();
}

void TfsZoneStore::collectOverlayPrimitives(
    int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
    std::vector<ZoneOverlayPrimitive> &out) const {
  collectOverlayPrimitivesForActiveZone(min_x, min_y, max_x, max_y, floor, 0,
                                        out);
}

void TfsZoneStore::collectOverlayPrimitivesForActiveZone(
    int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
    uint16_t active_zone_id, std::vector<ZoneOverlayPrimitive> &out) const {
  visible_scratch_.clear();
  index_.collectVisibleTiles(min_x, min_y, max_x, max_y, floor,
                             visible_scratch_);
  if (visible_scratch_.empty()) {
    return;
  }

  visible_zones_scratch_.clear();
  for (const auto &[pos, ids] : visible_scratch_) {
    if (ids->empty()) {
      continue;
    }
    bool is_active = false;
    uint16_t primary_id = ids->front();
    uint16_t secondary_id = 0;
    if (active_zone_id != 0 &&
        std::binary_search(ids->begin(), ids->end(), active_zone_id)) {
      primary_id = active_zone_id;
      is_active = true;
      for (uint16_t zid : *ids) {
        if (zid != primary_id) {
          secondary_id = zid;
          break;
        }
      }
    } else if (ids->size() >= 2) {
      secondary_id = (*ids)[1];
    }

    uint8_t border_mask = 0;
    if (!index_.hasZoneId({pos.x, pos.y - 1, floor}, primary_id)) border_mask |= 1u;
    if (!index_.hasZoneId({pos.x, pos.y + 1, floor}, primary_id)) border_mask |= 2u;
    if (!index_.hasZoneId({pos.x - 1, pos.y, floor}, primary_id)) border_mask |= 4u;
    if (!index_.hasZoneId({pos.x + 1, pos.y, floor}, primary_id)) border_mask |= 8u;

    const ZoneColor c1 = TileZoneStoreBase::colorForId(primary_id);
    const ZoneColor c2 =
        (secondary_id != 0) ? TileZoneStoreBase::colorForId(secondary_id) : c1;
    const uint8_t alpha =
        is_active ? 115 : ((active_zone_id != 0) ? 64 : 96);

    out.push_back(TileCellOverlayPrimitive{
        .pos = pos,
        .r = c1.r,
        .g = c1.g,
        .b = c1.b,
        .a = alpha,
        .has_secondary = (secondary_id != 0),
        .r2 = c2.r,
        .g2 = c2.g,
        .b2 = c2.b,
        .border_mask = border_mask,
        .is_active = is_active,
    });
    for (uint16_t zid : *ids) {
      visible_zones_scratch_.insert(zid);
    }
  }

  emitted_label_anchors_scratch_.clear();
  const uint16_t floor_bit =
      (floor >= 0 && floor < 16) ? static_cast<uint16_t>(1u << floor) : 0;
  for (uint16_t zid : visible_zones_scratch_) {
    if ((index_.getFloorsMaskForZone(zid) & floor_bit) == 0) {
      continue;
    }
    for (const auto &cluster : index_.getClustersForZone(zid)) {
      if (cluster.anchor.z == floor && cluster.anchor.x >= min_x &&
          cluster.anchor.x <= max_x && cluster.anchor.y >= min_y &&
          cluster.anchor.y <= max_y) {
        if (!emitted_label_anchors_scratch_.insert(cluster.anchor).second) {
          continue;
        }
        const auto &anchor_ids = index_.getZoneIds(cluster.anchor);
        if (!anchor_ids.empty()) {
          const bool anchor_has_active =
              active_zone_id == 0 ||
              std::binary_search(anchor_ids.begin(), anchor_ids.end(),
                                 active_zone_id);
          const uint8_t label_alpha = anchor_has_active ? 255 : 190;
          out.push_back(ZoneClusterLabelPrimitive{
              cluster.anchor, formatZoneIdLabel(anchor_ids), 255, 255, 255,
              label_alpha});
        }
      }
    }
  }
}

} // namespace MapEditor::Domain
