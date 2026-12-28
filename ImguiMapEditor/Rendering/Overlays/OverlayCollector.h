#pragma once
#include <cstdint>
#include <glm/vec2.hpp>
#include <string>
#include <vector>


namespace MapEditor::Domain {
class Tile;
class Item;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {

struct OverlayEntry {
  const Domain::Tile *tile;
  glm::vec2 screen_pos;
  const std::string *waypoint_name =
      nullptr; // Pointer to name string in Waypoint struct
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
  std::vector<OverlayEntry> tooltips;
  std::vector<OverlayEntry> spawns;

  // Spawn positions for radius tinting and GPU center badges
  std::vector<SpawnRadiusEntry> spawn_radii;

  void clear() {
    tooltips.clear();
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
   * Collect overlay entries from a tile (spawns, tooltips).
   * Encapsulates tooltip eligibility logic.
   *
   * @param tile The tile to analyze
   * @param screen_x Screen X position
   * @param screen_y Screen Y position
   * @param show_tooltips Whether tooltip collection is enabled
   */
  void collectFromTile(const Domain::Tile &tile, float screen_x, float screen_y,
                       bool show_tooltips);

    /**
     * Directly add a tooltip entry (used by optimized render path).
     */
    void addTooltip(const Domain::Tile* tile, float screen_x, float screen_y) {
        tooltips.push_back({tile, {screen_x, screen_y}, nullptr});
    }

    /**
     * Directly add a spawn entry (used by optimized render path).
     */
    void addSpawn(const Domain::Tile* tile, float screen_x, float screen_y) {
        spawns.push_back({tile, {screen_x, screen_y}, nullptr});
    }

    /**
     * Helper to check if an item needs a tooltip.
     * Used by TileRenderer/ItemRenderer to avoid redundant iteration.
     */
    static bool needsTooltip(const Domain::Item* item);

    /**
     * Helper to check if a ground tile needs a tooltip.
     */
    static bool needsTooltip(const Domain::Tile* tile);
};

} // namespace MapEditor::Rendering
