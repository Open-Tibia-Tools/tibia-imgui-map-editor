#include "TileZoneStoreBase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_set>

namespace MapEditor::Domain {
namespace {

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
      static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(r * 255.0f)), 0, 255)),
      static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(g * 255.0f)), 0, 255)),
      static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(b * 255.0f)), 0, 255)),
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

ZoneColor TileZoneStoreBase::colorForId(uint16_t zone_id) noexcept {
  static const std::array<ZoneColor, kColorLutSize> kLut = buildGoldenRatioLut();
  if (zone_id == 0) {
    return kLut[0];
  }
  const size_t idx = static_cast<size_t>((zone_id - 1u) % (kColorLutSize - 1u)) + 1u;
  return kLut[idx];
}

const std::vector<ZoneColor> &TileZoneStoreBase::pastelPalette() noexcept {
  static const std::vector<ZoneColor> kPalette = [] {
    std::vector<ZoneColor> out;
    out.reserve(kColorLutSize);
    for (size_t i = 0; i < kColorLutSize; ++i) {
      out.push_back(colorForId(static_cast<uint16_t>(i)));
    }
    return out;
  }();
  return kPalette;
}

ZoneColor TileZoneStoreBase::pastelColorForId(uint16_t zone_id) noexcept {
  return colorForId(zone_id);
}

ZoneColor
TileZoneStoreBase::averageColorForIds(std::span<const uint16_t> ids) noexcept {
  if (ids.empty()) {
    return colorForId(0);
  }
  uint32_t r = 0;
  uint32_t g = 0;
  uint32_t b = 0;
  for (uint16_t id : ids) {
    const ZoneColor c = colorForId(id);
    r += c.r;
    g += c.g;
    b += c.b;
  }
  const uint32_t n = static_cast<uint32_t>(ids.size());
  return ZoneColor{static_cast<uint8_t>(r / n), static_cast<uint8_t>(g / n),
                   static_cast<uint8_t>(b / n)};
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

  std::unordered_set<Position> remaining(zit->second.begin(), zit->second.end());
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

const std::vector<CachedZoneCluster> &
TileZoneStoreBase::getClustersForZone(uint16_t zone_id) const {
  static const std::vector<CachedZoneCluster> kEmpty;
  if (zone_id == 0 || !zone_to_positions_.contains(zone_id)) {
    return kEmpty;
  }
  auto it = cluster_cache_.find(zone_id);
  if (it == cluster_cache_.end() || it->second.dirty) {
    rebuildClusterCache(zone_id);
    it = cluster_cache_.find(zone_id);
  }
  return (it != cluster_cache_.end()) ? it->second.clusters : kEmpty;
}

uint16_t TileZoneStoreBase::getFloorsMaskForZone(uint16_t zone_id) const {
  if (zone_id == 0 || !zone_to_positions_.contains(zone_id)) {
    return 0;
  }
  auto it = cluster_cache_.find(zone_id);
  if (it == cluster_cache_.end() || it->second.dirty) {
    rebuildClusterCache(zone_id);
    it = cluster_cache_.find(zone_id);
  }
  return (it != cluster_cache_.end()) ? it->second.floors_mask : 0;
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
