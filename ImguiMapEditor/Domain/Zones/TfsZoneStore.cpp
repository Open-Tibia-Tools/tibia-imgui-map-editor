#include "TfsZoneStore.h"
#include <string>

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
  if (payload.systemId() != ZoneSystems::kTfs) {
    return false;
  }
  const auto &tfs_payload = static_cast<const TfsZoneClipboardPayload &>(payload);
  return index_.applyRelative(tfs_payload.entries(), target_origin,
                              replace_existing);
}

void TfsZoneStore::clearPositions(std::span<const Position> positions) {
  index_.clearPositions(positions);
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
  std::vector<std::pair<Position, const std::vector<uint16_t> *>> visible;
  index_.collectVisibleTiles(min_x, min_y, max_x, max_y, floor, visible);
  if (visible.empty()) {
    return;
  }

  std::unordered_map<uint16_t, std::vector<Position>> by_zone;
  for (const auto &[pos, ids] : visible) {
    const ZoneColor c = TileZoneStoreBase::averageColorForIds(*ids);
    out.push_back(TileCellOverlayPrimitive{pos, c.r, c.g, c.b, 92});
    for (uint16_t zid : *ids) {
      by_zone[zid].push_back(pos);
    }
  }

  for (const auto &[zid, positions] : by_zone) {
    for (const auto &cluster : TileZoneStoreBase::findConnectedClusters(positions)) {
      const auto &anchor_ids = index_.getZoneIds(cluster.anchor);
      if (anchor_ids.empty()) {
        continue;
      }
      out.push_back(ZoneClusterLabelPrimitive{
          cluster.anchor, formatZoneIdLabel(anchor_ids), 255, 255, 255, 255});
    }
  }
}

} // namespace MapEditor::Domain
