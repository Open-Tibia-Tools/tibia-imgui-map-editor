#include "TileZoneStoreBase.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_set>

namespace MapEditor::Domain {

namespace {

constexpr size_t kMaxZonesPerTile = 65535u;

std::vector<ZoneColor> buildPastelPalette() {
  std::vector<ZoneColor> colors;
  int r = 250;
  int g = 100;
  int b = 100;
  constexpr int step = 25;
  bool incrementing = true;

  while (true) {
    ZoneColor c{static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                static_cast<uint8_t>(b)};
    if (std::find_if(colors.begin(), colors.end(), [&](const ZoneColor &e) {
          return e.r == c.r && e.g == c.g && e.b == c.b;
        }) == colors.end()) {
      colors.push_back(c);
    }

    if (g < 250 && incrementing) {
      g += step;
    } else if (r > 100 && !incrementing && g == 250) {
      r -= step;
    } else if (b < 250 && r == 100) {
      b += step;
    } else if (g > 100 && b == 250) {
      g -= step;
    } else if (r < 250 && g == 100) {
      r += step;
    } else if (b > 100 && r == 250) {
      b -= step;
    } else if (b == 100 && g == 250) {
      incrementing = false;
    }

    if (r == 250 && g == 100 && b == 100 && !incrementing) {
      break;
    }
  }
  return colors;
}

} // namespace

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
  if (auto zit = zone_to_positions_.find(zone_id);
      zit != zone_to_positions_.end()) {
    zit->second.erase(pos);
    if (zit->second.empty()) {
      zone_to_positions_.erase(zit);
    }
  }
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
      if (auto zit = zone_to_positions_.find(old_id);
          zit != zone_to_positions_.end()) {
        zit->second.erase(pos);
        if (zit->second.empty()) {
          zone_to_positions_.erase(zit);
        }
      }
    }
  }
  pos_to_zones_[pos] = normalized;
  for (uint16_t zid : normalized) {
    zone_to_positions_[zid].insert(pos);
  }
  return true;
}

bool TileZoneStoreBase::clearTile(const Position &pos) {
  auto pit = pos_to_zones_.find(pos);
  if (pit == pos_to_zones_.end()) {
    return false;
  }
  for (uint16_t zid : pit->second) {
    if (auto zit = zone_to_positions_.find(zid);
        zit != zone_to_positions_.end()) {
      zit->second.erase(pos);
      if (zit->second.empty()) {
        zone_to_positions_.erase(zit);
      }
    }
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
  pos_to_zones_.clear();
  zone_to_positions_.clear();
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
                                      bool replace_existing) {
  bool modified = false;
  for (const auto &[rel, ids] : entries) {
    const int64_t wx = static_cast<int64_t>(target_origin.x) + rel.x;
    const int64_t wy = static_cast<int64_t>(target_origin.y) + rel.y;
    const int64_t wz = static_cast<int64_t>(target_origin.z) + rel.z;
    if (wx < 0 || wy < 0 || wx > 65535 || wy > 65535 || wz < 0 || wz > 15) {
      continue;
    }
    const Position world_pos{static_cast<int32_t>(wx), static_cast<int32_t>(wy),
                             static_cast<int16_t>(wz)};
    if (replace_existing) {
      if (setZoneIds(world_pos, ids)) {
        modified = true;
      }
    } else {
      for (uint16_t zid : ids) {
        if (addZoneId(world_pos, zid)) {
          modified = true;
        }
      }
    }
  }
  return modified;
}

void TileZoneStoreBase::collectVisibleTiles(
    int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
    std::vector<std::pair<Position, const std::vector<uint16_t> *>> &out) const {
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

const std::vector<ZoneColor> &TileZoneStoreBase::pastelPalette() noexcept {
  static const std::vector<ZoneColor> kPalette = buildPastelPalette();
  return kPalette;
}

ZoneColor TileZoneStoreBase::pastelColorForId(uint16_t zone_id) noexcept {
  const auto &pal = pastelPalette();
  return pal[static_cast<size_t>(zone_id) % pal.size()];
}

ZoneColor
TileZoneStoreBase::averageColorForIds(std::span<const uint16_t> ids) noexcept {
  if (ids.empty()) {
    return ZoneColor{250, 100, 100};
  }
  uint32_t r = 0;
  uint32_t g = 0;
  uint32_t b = 0;
  for (uint16_t id : ids) {
    const ZoneColor c = pastelColorForId(id);
    r += c.r;
    g += c.g;
    b += c.b;
  }
  const uint32_t n = static_cast<uint32_t>(ids.size());
  return ZoneColor{static_cast<uint8_t>(r / n), static_cast<uint8_t>(g / n),
                   static_cast<uint8_t>(b / n)};
}

std::vector<ZoneCluster>
TileZoneStoreBase::findConnectedClusters(std::span<const Position> positions) {
  std::vector<ZoneCluster> clusters;
  if (positions.empty()) {
    return clusters;
  }

  std::unordered_set<Position> remaining(positions.begin(), positions.end());
  std::unordered_set<Position> visited;
  visited.reserve(remaining.size());
  std::queue<Position> q;

  for (const Position &seed : positions) {
    if (!visited.insert(seed).second) {
      continue;
    }

    ZoneCluster cluster;
    q.push(seed);
    int64_t sum_x = 0;
    int64_t sum_y = 0;

    while (!q.empty()) {
      const Position cur = q.front();
      q.pop();
      cluster.positions.push_back(cur);
      sum_x += cur.x;
      sum_y += cur.y;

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
        static_cast<double>(sum_x) / static_cast<double>(cluster.positions.size());
    const double cy =
        static_cast<double>(sum_y) / static_cast<double>(cluster.positions.size());
    double best_dist = std::numeric_limits<double>::max();
    cluster.anchor = cluster.positions.front();
    for (const Position &p : cluster.positions) {
      const double dx = static_cast<double>(p.x) - cx;
      const double dy = static_cast<double>(p.y) - cy;
      const double d2 = dx * dx + dy * dy;
      if (d2 < best_dist || (d2 == best_dist && p < cluster.anchor)) {
        best_dist = d2;
        cluster.anchor = p;
      }
    }
    clusters.push_back(std::move(cluster));
  }
  return clusters;
}

} // namespace MapEditor::Domain
