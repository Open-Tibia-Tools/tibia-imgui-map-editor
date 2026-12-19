#include "MenuBar.h"

#include <format>
#include <ranges>
#include <string>

#include <glad/glad.h>
#include <imgui.h>

#include "Input/Hotkeys.h"
#include "UI/Map/MapPanel.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor {
namespace Presentation {

void MenuBar::renderViewMenu() {
  using namespace Input::Hotkeys;

  if (ImGui::BeginMenu("View")) {
    // Zoom controls
    if (ImGui::BeginMenu("Zoom")) {
      if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS_PLUS " Zoom In",
                          formatShortcut(ZOOM_IN).c_str())) {
        view_settings_.zoomIn();
      }
      if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS_MINUS " Zoom Out",
                          formatShortcut(ZOOM_OUT).c_str())) {
        view_settings_.zoomOut();
      }
      if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS " Zoom 100%",
                          formatShortcut(ZOOM_RESET).c_str())) {
        view_settings_.zoomReset();
      }
      ImGui::EndMenu();
    }

    ImGui::Separator();

    // Display toggles - Core
    ImGui::MenuItem("Show Grid", formatShortcut(SHOW_GRID).c_str(),
                    &view_settings_.show_grid);
    ImGui::MenuItem("Show All Floors", formatShortcut(SHOW_ALL_FLOORS).c_str(),
                    &view_settings_.show_all_floors);
    ImGui::MenuItem("Ghost Items", formatShortcut(GHOST_ITEMS).c_str(),
                    &view_settings_.ghost_items);
    ImGui::MenuItem("Ghost Higher Floors",
                    formatShortcut(GHOST_HIGHER_FLOORS).c_str(),
                    &view_settings_.ghost_higher_floors);
    ImGui::MenuItem("Ghost Lower Floors",
                    formatShortcut(GHOST_LOWER_FLOORS).c_str(),
                    &view_settings_.ghost_lower_floors);
    ImGui::MenuItem("Show Shade", formatShortcut(SHOW_SHADE).c_str(),
                    &view_settings_.show_shade);
    ImGui::MenuItem("Show Lighting", "Shift+L",
                    &view_settings_.map_lighting_enabled);

    ImGui::Separator();

    // Overlay toggles
    ImGui::MenuItem("Show Wall Outlines", nullptr,
                    &view_settings_.show_wall_outline);
    ImGui::Separator();

    ImGui::MenuItem("Show Ingame Box", formatShortcut(SHOW_INGAME_BOX).c_str(),
                    &view_settings_.show_ingame_box);
    ImGui::MenuItem("Show Minimap", formatShortcut(SHOW_MINIMAP).c_str(),
                    &view_settings_.show_minimap_window);
    ImGui::MenuItem("Show as Minimap", formatShortcut(SHOW_AS_MINIMAP).c_str(),
                    &view_settings_.show_as_minimap);
    ImGui::MenuItem("Show Browse Tile", formatShortcut(SHOW_BROWSE_TILE).c_str(),
                    &view_settings_.show_browse_tile);
    ImGui::MenuItem(ICON_FA_PAINTBRUSH " Brush Settings", nullptr,
                    &view_settings_.show_brush_settings);
    ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS " Search Results", "Ctrl+Shift+F",
                    &view_settings_.show_search_results);

    ImGui::Separator();

    // Creature/Spawn toggles
    ImGui::MenuItem("Show Creatures", formatShortcut(SHOW_CREATURES).c_str(),
                    &view_settings_.show_creatures);
    ImGui::MenuItem("Animate Items", nullptr, &view_settings_.animate_items);
    ImGui::MenuItem("Animate Creatures", nullptr,
                    &view_settings_.animate_creatures);
    ImGui::MenuItem("Show Spawns", formatShortcut(SHOW_SPAWNS).c_str(),
                    &view_settings_.show_spawns);
    ImGui::MenuItem("Show Special Tiles", formatShortcut(SHOW_SPECIAL).c_str(),
                    &view_settings_.show_special_tiles);
    ImGui::MenuItem("Show Pathing", formatShortcut(SHOW_BLOCKING).c_str(),
                    &view_settings_.show_blocking);
    ImGui::MenuItem("Show Houses", formatShortcut(SHOW_HOUSES).c_str(),
                    &view_settings_.show_houses);

    ImGui::Separator();

    // Tools
    ImGui::MenuItem("Highlight Items", formatShortcut(HIGHLIGHT_ITEMS).c_str(),
                    &view_settings_.highlight_items);
    ImGui::MenuItem("Highlight Locked Doors", nullptr,
                    &view_settings_.highlight_locked_doors);
    ImGui::MenuItem("Show Tooltips", formatShortcut(SHOW_TOOLTIPS).c_str(),
                    &view_settings_.show_tooltips);
    ImGui::MenuItem("Show Waypoints", nullptr, &view_settings_.show_waypoints);

    ImGui::Separator();

    // Floor selection
    if (ImGui::BeginMenu("Floor")) {
      for (int floor : std::views::iota(0, 16)) {
        std::string label = std::format("Floor {}", floor);
        if (ImGui::RadioButton(label.c_str(),
                               view_settings_.current_floor == floor)) {
          view_settings_.current_floor = static_cast<int16_t>(floor);
          if (map_panel_) {
            map_panel_->setCurrentFloor(floor);
          }
        }
      }
      ImGui::EndMenu();
    }

    ImGui::EndMenu();
  }
}

} // namespace Presentation
} // namespace MapEditor
