#include "TileZoneStoreBase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_set>
#include <utility>

namespace MapEditor::Domain {

namespace {

constexpr size_t kMaxZonesPerTile = 65535u;
constexpr size_t kColorLutSize = 1024u;
constexpr float kGoldenRatioConjugate = 0.6180339887498949f;

ZoneColor hsvToRgb(float h6, float s, float v) noexcept {
  const int sector = static_cast<int>(std::floor(h6)) % 6;
  const float f = h6 - std::floor(h6);
  const float p = v * (1.0f - s);
  const float q = v * (1.0f - f * s);
  const float t = v * (1.0f - (1.0f - f) * s);
  float r = v, g = t, b = p;
  switch (sector) {
  case 0: r = v; g = t; b = p; break;
  case 1: r = q; g = v; b = p; break;
  case 2: r = p; g = v; b = t; break;
  case 3: r = p; g = q; b = v; break;
  case 4: r = t; g = p; b = v; break;
  default: r = v; g = p; b = q; break;
  }
  return ZoneColor{
      static_cast<uint8_t>(
          std::clamp(static_cast<int>(std::lround(r * 255.0f)), 0, 255)),
      static_cast<uint8_t>(
          std::clamp(static_cast<int>(std::lround(g * 255.0f)), 0, 255)),
      static_cast<uint8_t>(
          std::clamp(static_cast<int>(std::lround(b * 255.0f)), 0, 255)),
  };
}

std::array<ZoneColor, kColorLutSize> buildGoldenRatioLut() noexcept {
  std::array<ZoneColor, kColorLutSize> lut{};
  lut[0] = ZoneColor{140, 140, 140};
  for (size_t i = 1; i < kColorLutSize; ++i) {
    const float hue =
        std::fmod(static_cast<float>(i) * kGoldenRatioConjugate, 1.0f) * 6.0f;
    lut[i] = hsvToRgb(hue, 0.72f, 0.88f);
  }
  return lut;
}

bool clusterOrderLess(const CachedZoneCluster &a,
                      const CachedZoneCluster &b) noexcept {
  if (a.anchor.z != b.anchor.z) return a.anchor.z < b.anchor.z;
  if (a.anchor.y != b.anchor.y) return a.anchor.y < b.anchor.y;
  return a.anchor.x < b.anchor.x;
}

} // namespace

void TileZoneStoreBase::erasePositionFromZone(uint16_t zone_id,
                                              const Position &pos) {
  if (auto zit = zone_to_positions_.find(zone_id);
      zit != zone_to_positions_.end()) {
    zit->second.erase(pos);
    if (zit->second.empty()) {
      zone_to_positions_.erase(zit);
    }
  }
  markZoneDirty(zone_id);
}

void TileZoneStoreBase::markZoneDirty(uint16_t zone_id) noexcept {
  if (zone_id == 0) {
    return;
  }
  ++mutation_epoch_;
  auto it = cluster_cache_.find(zone_id);
  if (it != cluster_cache_.end()) {
    it->second.dirty = true;
  }
}

bool TileZoneStoreBase::addZoneId(const Position &pos, uint16_t zone_id) {
  if (zone_id == 0) {
    return false;
  }
  auto &zids = pos_to_zones_[pos];
  auto it = std::lower_bound(zids.begin(), zids.end(), zone_id);
  if (it != zids.end() && *it == zone_id) {
    return false;
  }
  if (zids.size() >= kMaxZonesPerTile) {
    return false;
  }
  zids.insert(it, zone_id);
  zone_to_positions_[zone_id].insert(pos);
  markZoneDirty(zone_id);
  return true;
}

bool TileZoneStoreBase::removeZoneId(const Position &pos, uint16_t zone_id) {
  if (zone_id == 0) {
    return false;
  }
  auto pit = pos_to_zones_.find(pos);
  if (pit == pos_to_zones_.end()) {
    return false;
  }
  auto &zids = pit->second;
  auto it = std::lower_bound(zids.begin(), zids.end(), zone_id);
  if (it == zids.end() || *it != zone_id) {
    return false;
  }
  zids.erase(it);
  if (zids.empty()) {
    pos_to_zones_.erase(pit);
  }
  erasePositionFromZone(zone_id, pos);
  return true;
}

bool TileZoneStoreBase::setZoneIds(const Position &pos,
                                   std::span<const uint16_t> zone_ids) {
  std::vector<uint16_t> normalized;
  normalized.reserve(zone_ids.size());
  for (uint16_t zid : zone_ids) {
    if (zid != 0) {
      normalized.push_back(zid);
    }
  }
  std::sort(normalized.begin(), normalized.end());
  normalized.erase(std::unique(normalized.begin(), normalized.end()),
                   normalized.end());
  if (normalized.size() > kMaxZonesPerTile) {
    normalized.resize(kMaxZonesPerTile);
  }

  auto pit = pos_to_zones_.find(pos);
  if (normalized.empty()) {
    if (pit == pos_to_zones_.end()) {
      return false;
    }
    return clearTile(pos);
  }
  if (pit != pos_to_zones_.end() && pit->second == normalized) {
    return false;
  }
  if (pit != pos_to_zones_.end()) {
    for (uint16_t old_id : pit->second) {
      erasePositionFromZone(old_id, pos);
    }
  }
  pos_to_zones_[pos] = normalized;
  for (uint16_t zid : normalized) {
    zone_to_positions_[zid].insert(pos);
    markZoneDirty(zid);
  }
  return true;
}

bool TileZoneStoreBase::clearTile(const Position &pos) {
  auto pit = pos_to_zones_.find(pos);
  if (pit == pos_to_zones_.end()) {
    return false;
  }
  for (uint16_t zid : pit->second) {
    erasePositionFromZone(zid, pos);
  }
  pos_to_zones_.erase(pit);
  return true;
}

void TileZoneStoreBase::clearPositions(std::span<const Position> positions) {
  for (const Position &pos : positions) {
    clearTile(pos);
  }
}

size_t TileZoneStoreBase::removeZoneFromAllTiles(uint16_t zone_id) {
  auto zit = zone_to_positions_.find(zone_id);
  if (zit == zone_to_positions_.end()) {
    return 0;
  }
  std::set<Position> positions = std::move(zit->second);
  zone_to_positions_.erase(zit);

  size_t removed = 0;
  for (const Position &pos : positions) {
    auto pit = pos_to_zones_.find(pos);
    if (pit == pos_to_zones_.end()) {
      continue;
    }
    auto &zids = pit->second;
    auto it = std::lower_bound(zids.begin(), zids.end(), zone_id);
    if (it != zids.end() && *it == zone_id) {
      zids.erase(it);
      ++removed;
    }
    if (zids.empty()) {
      pos_to_zones_.erase(pit);
    }
  }
  cluster_cache_.erase(zone_id);
  if (removed > 0u) {
    ++mutation_epoch_;
  }
  return removed;
}

bool TileZoneStoreBase::hasZoneId(const Position &pos,
                                  uint16_t zone_id) const noexcept {
  if (zone_id == 0) {
    return false;
  }
  auto pit = pos_to_zones_.find(pos);
  if (pit == pos_to_zones_.end()) {
    return false;
  }
  return std::binary_search(pit->second.begin(), pit->second.end(), zone_id);
}

bool TileZoneStoreBase::hasDataAt(const Position &pos) const noexcept {
  auto pit = pos_to_zones_.find(pos);
  return pit != pos_to_zones_.end() && !pit->second.empty();
}

const std::vector<uint16_t> &
TileZoneStoreBase::getZoneIds(const Position &pos) const noexcept {
  static const std::vector<uint16_t> kEmpty;
  auto pit = pos_to_zones_.find(pos);
  return (pit != pos_to_zones_.end()) ? pit->second : kEmpty;
}

const std::set<Position> &
TileZoneStoreBase::getPositionsForZone(uint16_t zone_id) const noexcept {
  static const std::set<Position> kEmpty;
  auto zit = zone_to_positions_.find(zone_id);
  return (zit != zone_to_positions_.end()) ? zit->second : kEmpty;
}

size_t TileZoneStoreBase::getTileCount(uint16_t zone_id) const noexcept {
  auto zit = zone_to_positions_.find(zone_id);
  return (zit != zone_to_positions_.end()) ? zit->second.size() : 0u;
}

std::vector<uint16_t> TileZoneStoreBase::getUsedZoneIds() const {
  std::vector<uint16_t> ids;
  ids.reserve(zone_to_positions_.size());
  for (const auto &[id, positions] : zone_to_positions_) {
    if (!positions.empty()) {
      ids.push_back(id);
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

void TileZoneStoreBase::clear() {
  if (!pos_to_zones_.empty() || !zone_to_positions_.empty() ||
      !cluster_cache_.empty()) {
    ++mutation_epoch_;
  }
  pos_to_zones_.clear();
  zone_to_positions_.clear();
  cluster_cache_.clear();
}

std::vector<RelativeZoneEntry>
TileZoneStoreBase::extractRelative(std::span<const Position> positions,
                                   const Position &origin) const {
  std::vector<RelativeZoneEntry> out;
  for (const Position &pos : positions) {
    auto pit = pos_to_zones_.find(pos);
    if (pit == pos_to_zones_.end() || pit->second.empty()) {
      continue;
    }
    const Position rel{pos.x - origin.x, pos.y - origin.y,
                       static_cast<int16_t>(pos.z - origin.z)};
    out.emplace_back(rel, pit->second);
  }
  return out;
}

bool TileZoneStoreBase::applyRelative(std::span<const RelativeZoneEntry> entries,
                                      const Position &target_origin,
                                      bool replace_existing, int32_t max_x,
                                      int32_t max_y,
                                      size_t *out_mutated_tiles) {
  const int64_t bound_x = std::clamp<int64_t>(max_x, 0, 65535);
  const int64_t bound_y = std::clamp<int64_t>(max_y, 0, 65535);
  bool modified = false;
  size_t mutated_tiles = 0u;
  for (const auto &[rel, ids] : entries) {
    const int64_t wx = static_cast<int64_t>(target_origin.x) + rel.x;
    const int64_t wy = static_cast<int64_t>(target_origin.y) + rel.y;
    const int64_t wz = static_cast<int64_t>(target_origin.z) + rel.z;
    if (wx < 0 || wy < 0 || wx > bound_x || wy > bound_y || wz < 0 || wz > 15) {
      continue;
    }
    const Position world_pos{static_cast<int32_t>(wx), static_cast<int32_t>(wy),
                             static_cast<int16_t>(wz)};
    bool tile_modified = false;
    if (replace_existing) {
      tile_modified = setZoneIds(world_pos, ids);
    } else {
      for (uint16_t zid : ids) {
        if (addZoneId(world_pos, zid)) {
          tile_modified = true;
        }
      }
    }
    if (tile_modified) {
      modified = true;
      ++mutated_tiles;
    }
  }
  if (out_mutated_tiles) {
    *out_mutated_tiles = mutated_tiles;
  }
  return modified;
}

void TileZoneStoreBase::collectVisibleTiles(
    int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
    std::vector<std::pair<Position, const std::vector<uint16_t> *>> &out)
    const {
  if (pos_to_zones_.empty() || min_x > max_x || min_y > max_y) {
    return;
  }
  const int64_t span_w = static_cast<int64_t>(max_x) - min_x + 1;
  const int64_t span_h = static_cast<int64_t>(max_y) - min_y + 1;
  const int64_t area = span_w * span_h;

  if (area > 0 && static_cast<size_t>(area) < pos_to_zones_.size()) {
    for (int32_t y = min_y; y <= max_y; ++y) {
      for (int32_t x = min_x; x <= max_x; ++x) {
        const Position p{x, y, floor};
        auto it = pos_to_zones_.find(p);
        if (it != pos_to_zones_.end() && !it->second.empty()) {
          out.emplace_back(p, &it->second);
        }
      }
    }
    return;
  }

  for (const auto &[pos, ids] : pos_to_zones_) {
    if (pos.z == floor && pos.x >= min_x && pos.x <= max_x && pos.y >= min_y &&
        pos.y <= max_y && !ids.empty()) {
      out.emplace_back(pos, &ids);
    }
  }
}

ZoneColor TileZoneStoreBase::colorForId(uint16_t zone_id) noexcept {
  static const std::array<ZoneColor, kColorLutSize> kLut =
      buildGoldenRatioLut();
  if (zone_id == 0) {
    return kLut[0];
  }
  const size_t idx =
      static_cast<size_t>((zone_id - 1u) % (kColorLutSize - 1u)) + 1u;
  return kLut[idx];
}

void TileZoneStoreBase::rebuildClusterCache(uint16_t zone_id) const {
  ZoneClusterCacheEntry &entry = cluster_cache_[zone_id];
  entry.dirty = false;
  entry.floors_mask = 0;
  entry.clusters.clear();

  auto zit = zone_to_positions_.find(zone_id);
  if (zit == zone_to_positions_.end() || zit->second.empty()) {
    return;
  }

  std::unordered_set<Position> remaining(zit->second.begin(),
                                         zit->second.end());
  std::unordered_set<Position> visited;
  visited.reserve(remaining.size());
  std::queue<Position> q;
  std::vector<Position> component;

  for (const Position &seed : zit->second) {
    if (!visited.insert(seed).second) {
      continue;
    }
    component.clear();
    q.push(seed);
    int64_t sum_x = 0;
    int64_t sum_y = 0;
    Position min_p = seed;
    Position max_p = seed;

    while (!q.empty()) {
      const Position cur = q.front();
      q.pop();
      component.push_back(cur);
      sum_x += cur.x;
      sum_y += cur.y;
      min_p.x = std::min(min_p.x, cur.x);
      min_p.y = std::min(min_p.y, cur.y);
      max_p.x = std::max(max_p.x, cur.x);
      max_p.y = std::max(max_p.y, cur.y);

      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const Position next{cur.x + dx, cur.y + dy, cur.z};
          if (remaining.contains(next) && visited.insert(next).second) {
            q.push(next);
          }
        }
      }
    }

    const double cx =
        static_cast<double>(sum_x) / static_cast<double>(component.size());
    const double cy =
        static_cast<double>(sum_y) / static_cast<double>(component.size());
    double best_dist = std::numeric_limits<double>::max();
    Position anchor = component.front();
    for (const Position &p : component) {
      const double dx = static_cast<double>(p.x) - cx;
      const double dy = static_cast<double>(p.y) - cy;
      const double d2 = dx * dx + dy * dy;
      if (d2 < best_dist || (d2 == best_dist && p < anchor)) {
        best_dist = d2;
        anchor = p;
      }
    }

    if (seed.z >= 0 && seed.z < 16) {
      entry.floors_mask |= static_cast<uint16_t>(1u << seed.z);
    }
    entry.clusters.push_back(CachedZoneCluster{
        .anchor = anchor,
        .min_pos = min_p,
        .max_pos = max_p,
        .tile_count = component.size(),
    });
  }

  std::sort(entry.clusters.begin(), entry.clusters.end(), clusterOrderLess);
}

const TileZoneStoreBase::ZoneClusterCacheEntry *
TileZoneStoreBase::ensureClusterCache(uint16_t zone_id) const {
  if (zone_id == 0 || !zone_to_positions_.contains(zone_id)) {
    return nullptr;
  }
  auto it = cluster_cache_.find(zone_id);
  if (it == cluster_cache_.end() || it->second.dirty) {
    rebuildClusterCache(zone_id);
    it = cluster_cache_.find(zone_id);
  }
  return (it != cluster_cache_.end()) ? &it->second : nullptr;
}

const std::vector<CachedZoneCluster> &
TileZoneStoreBase::getClustersForZone(uint16_t zone_id) const {
  static const std::vector<CachedZoneCluster> kEmpty;
  const ZoneClusterCacheEntry *entry = ensureClusterCache(zone_id);
  return entry ? entry->clusters : kEmpty;
}

uint16_t TileZoneStoreBase::getFloorsMaskForZone(uint16_t zone_id) const {
  const ZoneClusterCacheEntry *entry = ensureClusterCache(zone_id);
  return entry ? entry->floors_mask : 0u;
}

} // namespace MapEditor::Domain
