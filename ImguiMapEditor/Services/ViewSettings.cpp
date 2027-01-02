#include "ViewSettings.h"
#include "ConfigService.h"
#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>

namespace MapEditor {
namespace Services {
namespace {

[[nodiscard]] Core::Tooltips::MapCardFilterState
parseDisabledMapCardSlots(std::string_view raw) noexcept {
  Core::Tooltips::MapCardFilterState state{};
  state.setAll(true);
  size_t pos = 0u;
  while (pos < raw.size()) {
    const size_t comma = raw.find(',', pos);
    std::string_view token =
        (comma == std::string_view::npos) ? raw.substr(pos)
                                          : raw.substr(pos, comma - pos);
    auto isWs = [](char ch) noexcept {
      return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    };
    while (!token.empty() && isWs(token.front())) {
      token.remove_prefix(1u);
    }
    while (!token.empty() && isWs(token.back())) {
      token.remove_suffix(1u);
    }
    if (!token.empty()) {
      unsigned int slot = 0u;
      const char *begin = token.data();
      const char *end = begin + token.size();
      const auto [ptr, ec] = std::from_chars(begin, end, slot);
      if (ec == std::errc{} && ptr == end &&
          slot >= Core::Tooltips::kMinMapCardSlot &&
          slot <= Core::Tooltips::kMaxMapCardSlot) {
        state.setSlotEnabled(static_cast<uint8_t>(slot), false);
      }
    }
    if (comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1u;
  }
  return state;
}

[[nodiscard]] std::string
formatDisabledMapCardSlots(const Core::Tooltips::MapCardFilterState &state) {
  std::string out;
  for (uint8_t slot = Core::Tooltips::kMinMapCardSlot;
       slot <= Core::Tooltips::kMaxMapCardSlot; ++slot) {
    if (!state.isSlotEnabled(slot)) {
      if (!out.empty()) {
        out.push_back(',');
      }
      out += std::to_string(static_cast<unsigned int>(slot));
    }
  }
  return out;
}

} // namespace

void ViewSettings::loadFromConfig(const ConfigService &config) {
  // Core Display
  show_grid = config.get<bool>("view.show_grid", true);
  show_all_floors = config.get<bool>("view.show_all_floors", true);
  floor_visibility_mode = Core::sanitizeFloorVisibilityMode(
      config.get<int>("view.floor_visibility_mode",
                      static_cast<int>(Core::FloorVisibilityMode::ClientVisible)));
  ghost_items = config.get<bool>("view.ghost_items", false);
  ghost_higher_floors = config.get<bool>("view.ghost_higher_floors", false);
  ghost_lower_floors = config.get<bool>("view.ghost_lower_floors", false);
  show_shade = config.get<bool>("view.show_shade", true);

  // Overlays
  show_spawns = config.get<bool>("view.show_spawns", true);
  show_creatures = config.get<bool>("view.show_creatures", true);
  show_creature_names = config.get<bool>("view.show_creature_names", true);
  show_creature_timers = config.get<bool>("view.show_creature_timers", true);
  show_spawn_radius = config.get<bool>("view.show_spawn_radius", true);
  animate_items = config.get<bool>("view.animate_items", true);
  animate_creatures = config.get<bool>("view.animate_creatures", true);
  show_blocking = config.get<bool>("view.show_blocking", false);
  show_special_tiles = config.get<bool>("view.show_special_tiles", true);
  show_zones = config.get<bool>("view.show_zones", true);
  show_houses = config.get<bool>("view.show_houses", false);
  ext_house_shader = config.get<bool>("view.ext_house_shader", true);
  ext_pathing_shader = config.get<bool>("view.ext_pathing_shader", true);
  show_technical_items = config.get<bool>("view.show_technical_items", true);
  show_invalid_tiles = config.get<bool>("view.show_invalid_tiles", true);
  show_invalid_zones = config.get<bool>("view.show_invalid_zones", true);
  show_missing_ground = config.get<bool>("view.show_missing_ground", false);
  highlight_items = config.get<bool>("view.highlight_items", false);
  highlight_locked_doors =
      config.get<bool>("view.highlight_locked_doors", true);
  show_invalid_items = config.get<bool>("view.show_invalid_items", false);

  // Preview
  show_ingame_box = config.get<bool>("view.show_ingame_box", false);
  show_tooltips = config.get<bool>("view.show_tooltips", true);
  map_card_filters = parseDisabledMapCardSlots(
      config.get<std::string>("view.map_card_disabled_slots", std::string{}));

  // Lighting Settings
  map_lighting_enabled = config.get<bool>("view.map_lighting_enabled", false);
  map_server_light_intensity = std::clamp(
      config.get<int>("view.map_server_light_intensity", 40), 0, 255);
  map_server_light_color = std::clamp(
      config.get<int>("view.map_server_light_color", 215), 1, 215);
  map_client_ambient_percent = std::clamp(
      config.get<int>("view.map_client_ambient_percent", 0), 0, 100);

  preview_lighting_enabled =
      config.get<bool>("view.preview_lighting_enabled", true);
  preview_light_sync_with_map =
      config.get<bool>("view.preview_light_sync_with_map", true);
  preview_server_light_intensity = std::clamp(
      config.get<int>("view.preview_server_light_intensity", 250), 0, 255);
  preview_server_light_color = std::clamp(
      config.get<int>("view.preview_server_light_color", 215), 1, 215);
  preview_client_ambient_percent = std::clamp(
      config.get<int>("view.preview_client_ambient_percent", 0), 0, 100);

  show_minimap_window = config.get<bool>("view.show_minimap_window", false);
  show_minimap_view_box = config.get<bool>("view.show_minimap_view_box", true);
  show_as_minimap = config.get<bool>("view.show_as_minimap", false);
  minimap_update_delay_ms = std::clamp(
      config.get<int>("view.minimap_update_delay_ms", 16), 0, 5000);
  show_browse_tile = config.get<bool>("view.show_browse_tile", false);
  show_waypoints = config.get<bool>("view.show_waypoints", true);
  show_towns = config.get<bool>("view.show_towns", false);
  show_zone_borders = config.get<bool>("view.show_zone_borders", true);
  always_show_zones = config.get<bool>("view.always_show_zones", false);

  // Zoom (don't persist floor - that's per-session)
  zoom = config.get<float>("view.zoom", 1.0f);
}

void ViewSettings::saveToConfig(ConfigService &config) const {
  // Core Display
  config.set("view.show_grid", show_grid);
  config.set("view.show_all_floors", show_all_floors);
  config.set("view.floor_visibility_mode",
             static_cast<int>(floor_visibility_mode));
  config.set("view.ghost_items", ghost_items);
  config.set("view.ghost_higher_floors", ghost_higher_floors);
  config.set("view.ghost_lower_floors", ghost_lower_floors);
  config.set("view.show_shade", show_shade);

  // Overlays
  config.set("view.show_spawns", show_spawns);
  config.set("view.show_creatures", show_creatures);
  config.set("view.show_creature_names", show_creature_names);
  config.set("view.show_creature_timers", show_creature_timers);
  config.set("view.show_spawn_radius", show_spawn_radius);
  config.set("view.animate_items", animate_items);
  config.set("view.animate_creatures", animate_creatures);
  config.set("view.show_blocking", show_blocking);
  config.set("view.show_special_tiles", show_special_tiles);
  config.set("view.show_zone_borders", show_zone_borders);
  config.set("view.show_zones", show_zones);
  config.set("view.show_houses", show_houses);
  config.set("view.ext_house_shader", ext_house_shader);
  config.set("view.ext_pathing_shader", ext_pathing_shader);
  config.set("view.show_technical_items", show_technical_items);
  config.set("view.show_invalid_tiles", show_invalid_tiles);
  config.set("view.show_invalid_zones", show_invalid_zones);
  config.set("view.show_missing_ground", show_missing_ground);
  config.set("view.highlight_items", highlight_items);
  config.set("view.highlight_locked_doors", highlight_locked_doors);
  config.set("view.show_invalid_items", show_invalid_items);

  // Preview
  config.set("view.show_ingame_box", show_ingame_box);
  config.set("view.show_tooltips", show_tooltips);
  config.set("view.map_card_disabled_slots",
             formatDisabledMapCardSlots(map_card_filters));

  // Lighting Settings
  config.set("view.map_lighting_enabled", map_lighting_enabled);
  config.set("view.map_server_light_intensity",
             std::clamp(map_server_light_intensity, 0, 255));
  config.set("view.map_server_light_color",
             std::clamp(map_server_light_color, 1, 215));
  config.set("view.map_client_ambient_percent",
             std::clamp(map_client_ambient_percent, 0, 100));

  config.set("view.preview_lighting_enabled", preview_lighting_enabled);
  config.set("view.preview_light_sync_with_map", preview_light_sync_with_map);
  config.set("view.preview_server_light_intensity",
             std::clamp(preview_server_light_intensity, 0, 255));
  config.set("view.preview_server_light_color",
             std::clamp(preview_server_light_color, 1, 215));
  config.set("view.preview_client_ambient_percent",
             std::clamp(preview_client_ambient_percent, 0, 100));

  config.set("view.show_minimap_window", show_minimap_window);
  config.set("view.show_minimap_view_box", show_minimap_view_box);
  config.set("view.show_as_minimap", show_as_minimap);
  config.set("view.minimap_update_delay_ms",
             std::clamp(minimap_update_delay_ms, 0, 5000));
  config.set("view.show_browse_tile", show_browse_tile);
  config.set("view.show_waypoints", show_waypoints);
  config.set("view.show_towns", show_towns);
  config.set("view.always_show_zones", always_show_zones);

  // Zoom
  config.set("view.zoom", zoom);
}

void ViewSettings::zoomIn() { zoom = std::min(MAX_ZOOM, zoom + ZOOM_STEP); }

void ViewSettings::zoomOut() { zoom = std::max(MIN_ZOOM, zoom - ZOOM_STEP); }

void ViewSettings::zoomReset() { zoom = 1.0f; }

void ViewSettings::floorUp() {
  if (current_floor > 0) {
    current_floor--;
  }
}

void ViewSettings::floorDown() {
  if (current_floor < 15) {
    current_floor++;
  }
}

} // namespace Services
} // namespace MapEditor
