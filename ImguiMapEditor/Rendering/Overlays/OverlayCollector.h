#pragma once
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {

struct OverlayEntry {
  const Domain::Tile *tile = nullptr;
};

/**
 * Spawn position + radius for spawn area tinting.
 */
struct SpawnRadiusEntry {
  int32_t center_x;
  int32_t center_y;
  int32_t floor;
  int32_t radius;
  int32_t creature_count = 0;
  bool is_npc = false;
  bool draw_center_indicator = true;
};

struct OverlayCollector {
  std::vector<OverlayEntry> spawns;

  // Spawn positions for radius tinting and GPU center badges
  std::vector<SpawnRadiusEntry> spawn_radii;

  void clear() {
    spawns.clear();
    spawn_radii.clear();
  }

  /**
   * Register a spawn for radius tinting and GPU center indicator rendering.
   */
  void addSpawnRadius(int32_t x, int32_t y, int32_t z, int32_t radius,
                      int32_t creature_count = 0, bool is_npc = false,
                      bool draw_center_indicator = true) {
    spawn_radii.push_back(
        {x, y, z, radius, creature_count, is_npc, draw_center_indicator});
  }

  /**
   * Directly add a spawn entry (used by optimized render path).
   */
  void addSpawn(const Domain::Tile *tile) { spawns.push_back({tile}); }
};

} // namespace MapEditor::Rendering
