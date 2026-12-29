#include "Services/Zones/TileFlagClusters.h"
#include "Services/Zones/TileFlagColors.h"
#include <algorithm>
#include <array>

namespace MapEditor::Services::Zones {
namespace {

inline constexpr std::array<std::pair<int32_t, int32_t>, 4> kDirs = {
    {{0, -1}, {0, 1}, {-1, 0}, {1, 0}}};

struct ClusterBounds2D {
  int32_t min_x = 0;
  int32_t max_x = 0;
  int32_t min_y = 0;
  int32_t max_y = 0;
};

[[nodiscard]] ClusterBounds2D computeClusterBounds(
    const std::vector<std::pair<int32_t, int32_t>> &tiles) noexcept {
  ClusterBounds2D b{
      .min_x = tiles[0].first,
      .max_x = tiles[0].first,
      .min_y = tiles[0].second,
      .max_y = tiles[0].second,
  };
  for (const auto &[tx, ty] : tiles) {
    b.min_x = std::min(b.min_x, tx);
    b.max_x = std::max(b.max_x, tx);
    b.min_y = std::min(b.min_y, ty);
    b.max_y = std::max(b.max_y, ty);
  }
  return b;
}

[[nodiscard]] FlagClusterBadge makeClusterBadge(uint8_t bit, int32_t center_x,
                                                int32_t center_y, int16_t z,
                                                int32_t tile_count,
                                                int32_t cluster_w,
                                                int32_t cluster_h) noexcept {
  constexpr float kBaseW = 112.0f;
  float bw = kBaseW;
  float bh = 24.0f;
  if (tile_count > 4) {
    bw += 4.0f;
    bh = 25.0f;
  }
  if (tile_count > 25) {
    bw += 6.0f;
    bh = 26.0f;
  }
  const float max_bw =
      std::max(kBaseW, static_cast<float>(cluster_w * 32 - 4));
  const float max_bh = std::max(24.0f, static_cast<float>(cluster_h * 32 - 4));
  bw = std::min(bw, max_bw);
  bh = std::min(bh, max_bh);

  return FlagClusterBadge{
      .mask_bit = bit,
      .center_x = center_x,
      .center_y = center_y,
      .z = z,
      .tile_count = tile_count,
      .width = bw,
      .height = bh,
      .offset_x = 0.0f,
      .offset_y = 0.0f,
  };
}

} // namespace

void TileFlagClusters::populateFlagGrid(
    const FlagClusterBounds &bounds, int32_t grid_w, int32_t grid_h,
    std::span<const VisibleFlagTile> visible_tiles) {
  const size_t total_cells = static_cast<size_t>(grid_w) * grid_h;
  if (tile_grid_.size() < total_cells) {
    tile_grid_.resize(total_cells);
    visited_grid_.resize(total_cells);
  }
  std::fill_n(tile_grid_.data(), total_cells, static_cast<uint8_t>(0));
  std::fill_n(visited_grid_.data(), total_cells, static_cast<uint8_t>(0));

  for (const auto &vt : visible_tiles) {
    const int32_t lx = vt.x - bounds.start_x;
    const int32_t ly = vt.y - bounds.start_y;
    if (lx >= 0 && lx < grid_w && ly >= 0 && ly < grid_h) {
      tile_grid_[static_cast<size_t>(ly) * grid_w + lx] = vt.mask;
    }
  }
}

void TileFlagClusters::collectConnectedCluster(const FlagClusterBounds &bounds,
                                               int32_t grid_w, int32_t grid_h,
                                               uint8_t bit, int32_t start_x,
                                               int32_t start_y,
                                               size_t start_idx) {
  cluster_tiles_.clear();
  bfs_queue_.clear();
  visited_grid_[start_idx] |= bit;
  bfs_queue_.emplace_back(start_x, start_y);

  while (!bfs_queue_.empty()) {
    const auto [cx, cy] = bfs_queue_.front();
    bfs_queue_.pop_front();
    cluster_tiles_.emplace_back(cx, cy);

    for (const auto [dx, dy] : kDirs) {
      const int32_t nx = cx + dx;
      const int32_t ny = cy + dy;
      const int32_t nlx = nx - bounds.start_x;
      const int32_t nly = ny - bounds.start_y;
      if (nlx < 0 || nlx >= grid_w || nly < 0 || nly >= grid_h) {
        continue;
      }
      const size_t nidx = static_cast<size_t>(nly) * grid_w + nlx;
      if ((tile_grid_[nidx] & bit) != 0 && (visited_grid_[nidx] & bit) == 0) {
        visited_grid_[nidx] |= bit;
        bfs_queue_.emplace_back(nx, ny);
      }
    }
  }
}

std::pair<int32_t, int32_t> TileFlagClusters::computeVisualCenter(
    int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y) {
  const int32_t c_w = max_x - min_x + 1;
  const int32_t c_h = max_y - min_y + 1;
  int32_t best_cx = cluster_tiles_[0].first;
  int32_t best_cy = cluster_tiles_[0].second;

  if (c_w <= 0 || c_h <= 0 || static_cast<size_t>(c_w) * c_h > 65536) {
    return {best_cx, best_cy};
  }

  const size_t cluster_cells = static_cast<size_t>(c_w) * c_h;
  if (cluster_dist_.size() < cluster_cells) {
    cluster_dist_.resize(cluster_cells);
    cluster_in_cluster_.resize(cluster_cells);
  }
  std::fill_n(cluster_dist_.data(), cluster_cells, 0);
  std::fill_n(cluster_in_cluster_.data(), cluster_cells, static_cast<uint8_t>(0));
  dt_queue_.clear();

  for (const auto &[tx, ty] : cluster_tiles_) {
    cluster_in_cluster_[static_cast<size_t>(ty - min_y) * c_w + (tx - min_x)] = 1;
  }
  for (const auto &[tx, ty] : cluster_tiles_) {
    const int32_t clx = tx - min_x;
    const int32_t cly = ty - min_y;
    bool is_boundary = false;
    for (const auto [dx, dy] : kDirs) {
      const int32_t nclx = clx + dx;
      const int32_t ncly = cly + dy;
      if (nclx < 0 || nclx >= c_w || ncly < 0 || ncly >= c_h ||
          !cluster_in_cluster_[static_cast<size_t>(ncly) * c_w + nclx]) {
        is_boundary = true;
        break;
      }
    }
    if (is_boundary) {
      cluster_dist_[static_cast<size_t>(cly) * c_w + clx] = 1;
      dt_queue_.emplace_back(tx, ty);
    }
  }

  int32_t max_dist = 1;
  while (!dt_queue_.empty()) {
    const auto [cx, cy] = dt_queue_.front();
    dt_queue_.pop_front();
    const int32_t cur_d =
        cluster_dist_[static_cast<size_t>(cy - min_y) * c_w + (cx - min_x)];
    max_dist = std::max(max_dist, cur_d);
    for (const auto [dx, dy] : kDirs) {
      const int32_t nx = cx + dx;
      const int32_t ny = cy + dy;
      const int32_t nclx = nx - min_x;
      const int32_t ncly = ny - min_y;
      if (nclx >= 0 && nclx < c_w && ncly >= 0 && ncly < c_h) {
        const size_t nidx = static_cast<size_t>(ncly) * c_w + nclx;
        if (cluster_in_cluster_[nidx] && cluster_dist_[nidx] == 0) {
          cluster_dist_[nidx] = cur_d + 1;
          dt_queue_.emplace_back(nx, ny);
        }
      }
    }
  }

  const float mid_x = (min_x + max_x) * 0.5f;
  const float mid_y = (min_y + max_y) * 0.5f;
  float min_dist_to_mid = 1e9f;
  for (const auto &[tx, ty] : cluster_tiles_) {
    const int32_t d =
        cluster_dist_[static_cast<size_t>(ty - min_y) * c_w + (tx - min_x)];
    if (d == max_dist) {
      const float dist_mid =
          (tx - mid_x) * (tx - mid_x) + (ty - mid_y) * (ty - mid_y);
      if (dist_mid < min_dist_to_mid) {
        min_dist_to_mid = dist_mid;
        best_cx = tx;
        best_cy = ty;
      }
    }
  }
  return {best_cx, best_cy};
}

void TileFlagClusters::resolveOverlappingBadgeOffsets() {
  if (badges_.size() <= 1) {
    return;
  }

  badge_keys_.clear();
  badge_keys_.reserve(badges_.size());
  for (size_t i = 0; i < badges_.size(); ++i) {
    const uint64_t key =
        (static_cast<uint64_t>(static_cast<uint32_t>(badges_[i].center_x))
         << 32) |
        static_cast<uint32_t>(badges_[i].center_y);
    badge_keys_.emplace_back(key, i);
  }
  std::sort(badge_keys_.begin(), badge_keys_.end(),
            [](const auto &a, const auto &b) { return a.first < b.first; });

  size_t run_start = 0;
  while (run_start < badge_keys_.size()) {
    size_t run_end = run_start + 1;
    while (run_end < badge_keys_.size() &&
           badge_keys_[run_end].first == badge_keys_[run_start].first) {
      ++run_end;
    }
    const size_t group_size = run_end - run_start;
    if (group_size == 1) {
      badges_[badge_keys_[run_start].second].offset_x = 0.0f;
      badges_[badge_keys_[run_start].second].offset_y = 0.0f;
    } else if (group_size == 2) {
      const size_t i0 = badge_keys_[run_start].second;
      const size_t i1 = badge_keys_[run_start + 1].second;
      const float w0 = badges_[i0].width;
      const float w1 = badges_[i1].width;
      constexpr float kGap = 2.0f;
      const float total_w = w0 + kGap + w1;
      badges_[i0].offset_x = -total_w * 0.5f + w0 * 0.5f;
      badges_[i0].offset_y = 0.0f;
      badges_[i1].offset_x = total_w * 0.5f - w1 * 0.5f;
      badges_[i1].offset_y = 0.0f;
    } else {
      const size_t i0 = badge_keys_[run_start].second;
      const float shift_x = badges_[i0].width * 0.5f + 1.0f;
      const float shift_y = badges_[i0].height * 0.5f + 1.0f;
      badges_[i0].offset_x = -shift_x;
      badges_[i0].offset_y = -shift_y;
      badges_[badge_keys_[run_start + 1].second].offset_x = shift_x;
      badges_[badge_keys_[run_start + 1].second].offset_y = -shift_y;
      if (group_size >= 3) {
        badges_[badge_keys_[run_start + 2].second].offset_x = -shift_x;
        badges_[badge_keys_[run_start + 2].second].offset_y = shift_y;
      }
      if (group_size >= 4) {
        badges_[badge_keys_[run_start + 3].second].offset_x = shift_x;
        badges_[badge_keys_[run_start + 3].second].offset_y = shift_y;
      }
    }
    run_start = run_end;
  }
}

const std::vector<FlagClusterBadge> &
TileFlagClusters::findClusters(int16_t z, const FlagClusterBounds &bounds,
                               std::span<const VisibleFlagTile> visible_tiles) {
  badges_.clear();
  if (visible_tiles.empty()) {
    return badges_;
  }

  const int32_t grid_w = bounds.end_x - bounds.start_x + 1;
  const int32_t grid_h = bounds.end_y - bounds.start_y + 1;
  if (grid_w <= 0 || grid_h <= 0) {
    return badges_;
  }

  populateFlagGrid(bounds, grid_w, grid_h, visible_tiles);

  for (const auto &def : kPlayableFlagVisuals) {
    const uint8_t bit = def.maskBit;
    for (const auto &vt : visible_tiles) {
      if ((vt.mask & bit) == 0) {
        continue;
      }
      const int32_t start_lx = vt.x - bounds.start_x;
      const int32_t start_ly = vt.y - bounds.start_y;
      if (start_lx < 0 || start_lx >= grid_w || start_ly < 0 ||
          start_ly >= grid_h) {
        continue;
      }
      const size_t start_idx =
          static_cast<size_t>(start_ly) * grid_w + start_lx;
      if ((visited_grid_[start_idx] & bit) != 0) {
        continue;
      }

      collectConnectedCluster(bounds, grid_w, grid_h, bit, vt.x, vt.y,
                              start_idx);
      if (cluster_tiles_.empty()) {
        continue;
      }

      const ClusterBounds2D cb = computeClusterBounds(cluster_tiles_);
      const auto [best_cx, best_cy] =
          computeVisualCenter(cb.min_x, cb.max_x, cb.min_y, cb.max_y);
      badges_.push_back(makeClusterBadge(
          bit, best_cx, best_cy, z, static_cast<int32_t>(cluster_tiles_.size()),
          cb.max_x - cb.min_x + 1, cb.max_y - cb.min_y + 1));
    }
  }

  resolveOverlappingBadgeOffsets();
  return badges_;
}

} // namespace MapEditor::Services::Zones
