#pragma once

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include <cstdint>

namespace MapEditor {

namespace Services {
class ConfigService;
}

namespace Services {

/**
 * Centralized view settings for the map editor.
 * All display toggles are stored here and persisted via ConfigService.
 */
struct ViewSettings {
  // === Core Display ===
  bool show_grid = true;
  bool show_all_floors = true;
  Core::FloorVisibilityMode floor_visibility_mode =
      Core::FloorVisibilityMode::ClientVisible;
  bool ghost_items = false;
  bool ghost_higher_floors = false;
  bool ghost_lower_floors = false; // Render floor+1 at reduced alpha
  bool show_shade = true;

  // === Overlay Toggles ===
  bool show_spawns = true;
  bool show_creatures = true;
  bool show_creature_names = true;  // Show creature names and health bars
  bool show_creature_timers = true; // Show monster spawn timers
  bool show_spawn_radius = true; // Show spawn radius ground tint
  bool animate_items = true;     // Animate map items/grounds/effects
  bool animate_creatures = true; // Animate creatures in-place on tiles
  bool show_blocking = false;    // Pathing overlay
  bool show_special_tiles = true; // PZ, PVPZONE, etc.
  bool show_zone_borders = true;  // Outer borders for tile flags & zones (PoI badges follow show_special_tiles)
  bool show_zones = true;         // Canary / TFS zones overlay (Shift+Z; decoupled from always_show_zones)
  bool always_show_zones = false; // Show tile-flag overlays (PZ/NoPvP/etc.) even on empty/groundless tiles (decoupled from show_zones)
  bool show_houses = false;
  bool ext_house_shader = true;  // Extended house shader (walls/items + polish)
  bool ext_pathing_shader = true; // Extended pathing shader (stripes + walls/items)
  bool show_technical_items = true; // Invisible stairs/walk/block/light indicators
  bool show_invalid_tiles = true;   // Invalid ground/item indicator tiles
  bool show_invalid_zones = true;   // Preserved opaque OTBM tile data indicator
  bool show_missing_ground = false; // Highlight hidden or structural missing-ground tiles
  bool highlight_items = false;
  bool highlight_locked_doors = true;
  bool show_invalid_items = false;   // Red overlay on items with invalid IDs
  bool show_parity_warnings = true;  // Visual Error/Warning markers from MapParityValidator

  // === Preview ===
  bool show_ingame_box = false; // 15x11 floating preview window
  bool show_tooltips = true;
  bool lifo_equal_top_order_hint =
      false; // Approximate TFS 10.98 LIFO equal-top-order stacking in In-Game Preview

  // === Lighting Settings ===
  bool map_lighting_enabled = false;     // Enable lighting in main map viewport
  int map_server_light_intensity = 40;   // 0..255 server world light intensity
  int map_server_light_color = 215;      // 1..215 6x6x6 light color index
  int map_client_ambient_percent = 0;    // 0..100 client ambient floor percent
  int map_ambient_light = 255;           // Legacy compat (0 = dark, 255 = full bright)

  bool preview_lighting_enabled = true;    // Enable lighting in ingame preview
  bool preview_light_sync_with_map = true; // Mirror preview lighting sliders with main map
  int preview_server_light_intensity = 250;// 0..255 preview world light intensity
  int preview_server_light_color = 215;    // 1..215 6x6x6 light color index
  int preview_client_ambient_percent = 0;  // 0..100 preview ambient floor percent
  int preview_ambient_light = 255;         // Legacy compat (0 = dark, 255 = full bright)

  // === Windows & Additional Overlays ===
  bool show_minimap_window = false;
  bool show_minimap_view_box = true; // White camera viewport box on minimap
  bool show_as_minimap = false;      // Main canvas renders flat minimap colors
  int minimap_update_delay_ms = 200; // Debounce interval for live minimap edits
  bool show_browse_tile = false;     // Browse Tile dockable window
  bool show_brush_settings = true;  // Tool Options dockable window
  bool show_waypoints = true;
  bool show_wall_hooks = false;
  bool use_wall_hook_fallback = true; // Use walls.xml orientation fallback when DAT lacks hook flags
  bool show_wall_outline =
      false; // Orange blocking ground overlay + yellow wall lines
  bool show_towns = false;

  // === Zoom and Floor ===
  float zoom = 1.0f;
  int16_t current_floor = 7; // Ground floor
  float camera_x = 500.0f;   // Camera position for MapPanel sync
  float camera_y = 500.0f;

  // Zoom limits
  static constexpr float MIN_ZOOM = Config::Camera::MIN_ZOOM;
  static constexpr float MAX_ZOOM = Config::Camera::MAX_ZOOM;
  static constexpr float ZOOM_STEP = Config::Camera::ZOOM_STEP;

  // Persistence
  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

  // Helpers
  void zoomIn();
  void zoomOut();
  void zoomReset();
  void floorUp();
  void floorDown();
};

} // namespace Services
} // namespace MapEditor
