#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services::Zones {

struct VisibleFlagTile {
  int32_t x = 0;
  int32_t y = 0;
  uint8_t mask = 0;
};

struct FlagClusterBounds {
  int32_t start_x = 0;
  int32_t start_y = 0;
  int32_t end_x = 0;
  int32_t end_y = 0;
};

struct FlagClusterBadge {
  uint8_t mask_bit = 0;
  int32_t center_x = 0;
  int32_t center_y = 0;
  int16_t z = 0;
  int32_t tile_count = 0;
  float width = 112.0f;
  float height = 24.0f;
  float offset_x = 0.0f;
  float offset_y = 0.0f;
};

class TileFlagClusters {
public:
  [[nodiscard]] const std::vector<FlagClusterBadge> &
  findClusters(int16_t z, const FlagClusterBounds &bounds,
               std::span<const VisibleFlagTile> visible_tiles);

private:
  void populateFlagGrid(const FlagClusterBounds &bounds, int32_t grid_w,
                        int32_t grid_h,
                        std::span<const VisibleFlagTile> visible_tiles);
  void collectConnectedCluster(const FlagClusterBounds &bounds, int32_t grid_w,
                               int32_t grid_h, uint8_t bit, int32_t start_x,
                               int32_t start_y, size_t start_idx);
  [[nodiscard]] std::pair<int32_t, int32_t>
  computeVisualCenter(int32_t min_x, int32_t max_x, int32_t min_y,
                      int32_t max_y);
  void resolveOverlappingBadgeOffsets();

  std::vector<uint8_t> tile_grid_;
  std::vector<uint8_t> visited_grid_;
  std::vector<std::pair<int32_t, int32_t>> cluster_tiles_;
  std::deque<std::pair<int32_t, int32_t>> bfs_queue_;
  std::vector<int32_t> cluster_dist_;
  std::vector<uint8_t> cluster_in_cluster_;
  std::deque<std::pair<int32_t, int32_t>> dt_queue_;
  std::vector<std::pair<uint64_t, size_t>> badge_keys_;
  std::vector<FlagClusterBadge> badges_;
};

} // namespace MapEditor::Services::Zones
