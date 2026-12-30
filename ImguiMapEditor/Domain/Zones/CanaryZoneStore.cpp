#include "CanaryZoneStore.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <format>
#include <unordered_set>

namespace MapEditor::Domain {

namespace {

[[nodiscard]] bool isReservedZoneName(std::string_view name) noexcept {
  return Utils::equalsIgnoreCaseAscii(name, "default");
}

} // namespace

void CanaryZoneDelta::applyUndo(IZoneStore &store) const {
  if (store.systemId() != ZoneSystems::kCanary) {
    return;
  }
  auto &canary = static_cast<CanaryZoneStore &>(store);
  if (before_defs_.has_value()) {
    canary.setDefinitions(*before_defs_);
  }
  for (const auto &change : tile_changes_) {
    canary.setZoneIds(change.pos, change.before);
  }
}

void CanaryZoneDelta::applyRedo(IZoneStore &store) const {
  if (store.systemId() != ZoneSystems::kCanary) {
    return;
  }
  auto &canary = static_cast<CanaryZoneStore &>(store);
  if (after_defs_.has_value()) {
    canary.setDefinitions(*after_defs_);
  }
  for (const auto &change : tile_changes_) {
    canary.setZoneIds(change.pos, change.after);
  }
}

bool CanaryZoneDelta::changed() const noexcept {
  if (!tile_changes_.empty()) {
    return true;
  }
  return before_defs_.has_value() && after_defs_.has_value() &&
         (*before_defs_ != *after_defs_);
}

size_t CanaryZoneDelta::memsize() const noexcept {
  size_t total = sizeof(*this);
  for (const auto &c : tile_changes_) {
    total += c.memsize();
  }
  if (before_defs_) {
    for (const auto &[k, v] : *before_defs_) {
      total += sizeof(k) + v.capacity();
    }
  }
  if (after_defs_) {
    for (const auto &[k, v] : *after_defs_) {
      total += sizeof(k) + v.capacity();
    }
  }
  return total;
}

void CanaryZoneDelta::appendAffectedPositions(std::vector<Position> &out) const {
  for (const auto &c : tile_changes_) {
    out.push_back(c.pos);
  }
}

std::unique_ptr<IZoneStore> CanaryZoneStore::clone() const {
  auto copy = std::make_unique<CanaryZoneStore>();
  copy->zones_ = zones_;
  copy->index_ = index_;
  return copy;
}

void CanaryZoneStore::clear() {
  index_.clear();
  zones_.clear();
}

bool CanaryZoneStore::empty() const noexcept {
  return zones_.empty() && index_.empty();
}

bool CanaryZoneStore::hasDataAt(const Position &pos) const noexcept {
  return index_.hasDataAt(pos);
}

void CanaryZoneStore::addZone(uint16_t id, const std::string &name) {
  if (id == 0 || name.empty() || isReservedZoneName(name)) {
    return;
  }
  zones_[id] = name;
}

uint16_t CanaryZoneStore::createZone(const std::string &name) {
  if (name.empty() || isReservedZoneName(name) || findZoneIdByName(name) != 0) {
    return 0;
  }
  for (uint32_t candidate = 1; candidate <= 0xFFFFu; ++candidate) {
    const auto id = static_cast<uint16_t>(candidate);
    if (!zones_.contains(id) && index_.getTileCount(id) == 0) {
      zones_[id] = name;
      return id;
    }
  }
  return 0;
}

bool CanaryZoneStore::renameZone(uint16_t id, const std::string &new_name) {
  auto it = zones_.find(id);
  if (it == zones_.end() || new_name.empty() || isReservedZoneName(new_name)) {
    return false;
  }
  const uint16_t existing = findZoneIdByName(new_name);
  if (existing != 0 && existing != id) {
    return false;
  }
  it->second = new_name;
  return true;
}

bool CanaryZoneStore::removeZone(uint16_t id) {
  const bool erased_def = zones_.erase(id) > 0;
  const size_t removed_tiles = index_.removeZoneFromAllTiles(id);
  return erased_def || removed_tiles > 0;
}

std::string CanaryZoneStore::getZoneName(uint16_t id) const {
  auto it = zones_.find(id);
  return (it != zones_.end()) ? it->second : std::string{};
}

uint16_t CanaryZoneStore::findZoneIdByName(std::string_view name) const {
  for (const auto &[id, zone_name] : zones_) {
    if (zone_name == name) {
      return id;
    }
  }
  return 0;
}

void CanaryZoneStore::setDefinitions(
    std::unordered_map<uint16_t, std::string> defs) {
  zones_ = std::move(defs);
}

bool CanaryZoneStore::addZoneId(const Position &pos, uint16_t zone_id) {
  return index_.addZoneId(pos, zone_id);
}

bool CanaryZoneStore::removeZoneId(const Position &pos, uint16_t zone_id) {
  return index_.removeZoneId(pos, zone_id);
}

bool CanaryZoneStore::setZoneIds(const Position &pos,
                                 std::span<const uint16_t> zone_ids) {
  return index_.setZoneIds(pos, zone_ids);
}

bool CanaryZoneStore::clearTile(const Position &pos) {
  return index_.clearTile(pos);
}

bool CanaryZoneStore::hasZoneId(const Position &pos,
                                uint16_t zone_id) const noexcept {
  return index_.hasZoneId(pos, zone_id);
}

const std::vector<uint16_t> &
CanaryZoneStore::getZoneIds(const Position &pos) const noexcept {
  return index_.getZoneIds(pos);
}

const std::set<Position> &
CanaryZoneStore::getPositionsForZone(uint16_t zone_id) const noexcept {
  return index_.getPositionsForZone(zone_id);
}

const std::vector<CachedZoneCluster> &
CanaryZoneStore::getClustersForZone(uint16_t zone_id) const {
  return index_.getClustersForZone(zone_id);
}

size_t CanaryZoneStore::getTileCount(uint16_t zone_id) const noexcept {
  return index_.getTileCount(zone_id);
}

std::vector<uint16_t> CanaryZoneStore::getUsedZoneIds() const {
  return index_.getUsedZoneIds();
}

std::unique_ptr<IZoneClipboardPayload>
CanaryZoneStore::extractClipboardPayload(std::span<const Position> positions,
                                         const Position &origin) const {
  auto entries = index_.extractRelative(positions, origin);
  if (entries.empty()) {
    return nullptr;
  }
  std::unordered_map<uint16_t, std::string> defs;
  for (const auto &[rel, ids] : entries) {
    (void)rel;
    for (uint16_t zid : ids) {
      if (defs.contains(zid)) {
        continue;
      }
      if (auto it = zones_.find(zid); it != zones_.end()) {
        defs.emplace(zid, it->second);
      }
    }
  }
  return std::make_unique<CanaryZoneClipboardPayload>(std::move(entries),
                                                      std::move(defs));
}

bool CanaryZoneStore::applyClipboardPayload(const IZoneClipboardPayload &payload,
                                            const Position &target_origin,
                                            bool replace_existing) {
  return applyClipboardPayload(payload, target_origin, replace_existing, 65535,
                               65535);
}

bool CanaryZoneStore::applyClipboardPayload(const IZoneClipboardPayload &payload,
                                            const Position &target_origin,
                                            bool replace_existing,
                                            int32_t max_x, int32_t max_y) {
  return applyClipboardPayloadImpl(payload, target_origin, replace_existing,
                                   max_x, max_y, nullptr);
}

size_t CanaryZoneStore::applyClipboardPayloadCounted(
    const IZoneClipboardPayload &payload, const Position &target_origin,
    bool replace_existing, int32_t max_x, int32_t max_y) {
  size_t mutated_tiles = 0u;
  (void)applyClipboardPayloadImpl(payload, target_origin, replace_existing,
                                  max_x, max_y, &mutated_tiles);
  return mutated_tiles;
}

bool CanaryZoneStore::applyClipboardPayloadImpl(
    const IZoneClipboardPayload &payload, const Position &target_origin,
    bool replace_existing, int32_t max_x, int32_t max_y,
    size_t *out_mutated_tiles) {
  if (out_mutated_tiles) {
    *out_mutated_tiles = 0u;
  }
  if (payload.systemId() != ZoneSystems::kCanary) {
    return false;
  }
  const auto &canary_payload =
      static_cast<const CanaryZoneClipboardPayload &>(payload);
  const int64_t bx = std::clamp<int64_t>(max_x, 0, 65535);
  const int64_t by = std::clamp<int64_t>(max_y, 0, 65535);
  const auto &defs = canary_payload.definitions();

  std::unordered_map<uint16_t, uint16_t> id_remap;
  std::vector<RelativeZoneEntry> remapped;
  bool defs_changed = false;
  for (const auto &[rel, src_ids] : canary_payload.entries()) {
    const int64_t wx = static_cast<int64_t>(target_origin.x) + rel.x;
    const int64_t wy = static_cast<int64_t>(target_origin.y) + rel.y;
    const int64_t wz = static_cast<int64_t>(target_origin.z) + rel.z;
    if (wx < 0 || wy < 0 || wx > bx || wy > by || wz < 0 || wz > 15) {
      continue;
    }
    if (defs.empty()) {
      remapped.emplace_back(rel, src_ids);
      continue;
    }
    std::vector<uint16_t> dst_ids;
    dst_ids.reserve(src_ids.size());
    for (uint16_t zid : src_ids) {
      if (auto it = id_remap.find(zid); it != id_remap.end()) {
        if (it->second != 0) dst_ids.push_back(it->second);
        continue;
      }
      auto dit = defs.find(zid);
      if (dit == defs.end()) {
        dst_ids.push_back(zid);
        continue;
      }
      uint16_t dst_id = dit->second.empty() ? 0 : findZoneIdByName(dit->second);
      if (dst_id == 0 && !dit->second.empty()) {
        if (recording_) recordMetadataBefore();
        dst_id = createZone(dit->second);
        if (dst_id != 0) defs_changed = true;
      }
      id_remap.emplace(zid, dst_id);
      if (dst_id != 0) dst_ids.push_back(dst_id);
    }
    if (!dst_ids.empty() || replace_existing) {
      remapped.emplace_back(rel, std::move(dst_ids));
    }
  }
  if (remapped.empty()) {
    return false;
  }
  return index_.applyRelative(remapped, target_origin, replace_existing, max_x,
                              max_y, out_mutated_tiles) ||
         defs_changed;
}

void CanaryZoneStore::clearPositions(std::span<const Position> positions) {
  index_.clearPositions(positions);
}

size_t CanaryZoneStore::cleanInvalidEntries(const ChunkedMap &map) {
  std::vector<Position> groundless_positions;
  std::vector<std::pair<Position, uint16_t>> orphan_refs;
  for (const auto &[pos, ids] : index_.allTileZones()) {
    const Tile *tile = map.getTile(pos);
    if (!tile || !tile->hasGround()) {
      groundless_positions.push_back(pos);
      continue;
    }
    for (uint16_t zid : ids) {
      if (!zones_.contains(zid)) {
        orphan_refs.emplace_back(pos, zid);
      }
    }
  }

  size_t removed = 0;
  for (const Position &pos : groundless_positions) {
    const size_t count = index_.getZoneIds(pos).size();
    if (index_.clearTile(pos)) {
      removed += count;
    }
  }
  for (const auto &[pos, zid] : orphan_refs) {
    if (index_.removeZoneId(pos, zid)) {
      ++removed;
    }
  }
  return removed;
}

void CanaryZoneStore::beginHistoryRecording() {
  recording_ = true;
  recorded_positions_.clear();
  recorded_defs_.reset();
}

void CanaryZoneStore::recordPositionsBefore(std::span<const Position> positions) {
  if (!recording_) {
    return;
  }
  for (const Position &pos : positions) {
    if (!recorded_positions_.contains(pos)) {
      recorded_positions_.emplace(pos, index_.getZoneIds(pos));
    }
  }
}

void CanaryZoneStore::recordMetadataBefore() {
  if (!recording_ || recorded_defs_.has_value()) {
    return;
  }
  recorded_defs_ = zones_;
}

std::unique_ptr<IZoneDelta> CanaryZoneStore::finishHistoryRecording() {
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
  std::optional<std::unordered_map<uint16_t, std::string>> before_defs =
      std::move(recorded_defs_);
  std::optional<std::unordered_map<uint16_t, std::string>> after_defs;
  if (before_defs.has_value() && *before_defs != zones_) {
    after_defs = zones_;
  } else {
    before_defs.reset();
  }
  recorded_positions_.clear();
  recorded_defs_.reset();

  if (changes.empty() && !before_defs.has_value()) {
    return nullptr;
  }
  return std::make_unique<CanaryZoneDelta>(
      std::move(changes), std::move(before_defs), std::move(after_defs));
}

void CanaryZoneStore::cancelHistoryRecording() {
  recording_ = false;
  recorded_positions_.clear();
  recorded_defs_.reset();
}

void CanaryZoneStore::collectOverlayPrimitives(
    int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
    std::vector<ZoneOverlayPrimitive> &out) const {
  collectOverlayPrimitivesForActiveZone(min_x, min_y, max_x, max_y, floor, 0,
                                        out);
}

void CanaryZoneStore::collectOverlayPrimitivesForActiveZone(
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

  const uint16_t floor_bit =
      (floor >= 0 && floor < 16) ? static_cast<uint16_t>(1u << floor) : 0;
  for (uint16_t zid : visible_zones_scratch_) {
    if ((index_.getFloorsMaskForZone(zid) & floor_bit) == 0) {
      continue;
    }
    const std::string name = getZoneName(zid);
    const std::string label =
        name.empty() ? std::format("Zone {}", zid) : name;
    const ZoneColor c = TileZoneStoreBase::colorForId(zid);
    const uint8_t label_alpha =
        (active_zone_id == 0 || zid == active_zone_id) ? 255 : 190;
    for (const auto &cluster : index_.getClustersForZone(zid)) {
      if (cluster.anchor.z == floor && cluster.anchor.x >= min_x &&
          cluster.anchor.x <= max_x && cluster.anchor.y >= min_y &&
          cluster.anchor.y <= max_y) {
        out.push_back(ZoneClusterLabelPrimitive{cluster.anchor, label, c.r, c.g,
                                                c.b, label_alpha});
      }
    }
  }
}

} // namespace MapEditor::Domain
