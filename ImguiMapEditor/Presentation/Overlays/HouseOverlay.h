#pragma once

#include "Domain/HouseMetrics.h"
#include <cstdint>
#include <imgui.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
struct House;
class ICoordinateTransformer;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {

/**
 * Renders centroid house badges on the active floor (name, [GH]/House tag,
 * #id, rent, walkable sqm, and town name) when show_houses is enabled.
 * Uses revision-keyed caching so steady-state render frames allocate zero
 * heap memory.
 */
class HouseOverlay {
public:
  HouseOverlay() = default;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map, int16_t floor, bool show_houses,
              bool show_as_minimap = false, uint32_t active_house_id = 0);

  void clearCache() noexcept;

private:
  struct CachedHouseBadge {
    uint32_t house_id = 0;
    Domain::HouseFloorSummary summary{};
    bool is_guildhall = false;
    std::string title_line;
    std::string detail_line;
  };

  void rebuildCache(const Domain::ChunkedMap &map, int16_t floor);

  const Domain::ChunkedMap *cached_map_ = nullptr;
  uint32_t cached_revision_ = 0;
  int16_t cached_floor_ = -1;
  std::vector<CachedHouseBadge> cached_badges_;
  std::vector<const Domain::House *> sorted_houses_scratch_;
  std::unordered_map<uint32_t, size_t> fallback_sqm_;
};

} // namespace MapEditor::Rendering
