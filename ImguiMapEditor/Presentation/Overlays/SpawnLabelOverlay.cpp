#include "SpawnLabelOverlay.h"
#include "Rendering/ColorFilter.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Rendering/Utils/CoordUtils.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace MapEditor {
namespace Rendering {

void SpawnLabelOverlay::renderFromCollector(
    ImDrawList *draw_list, const OverlayCollector *collector,
    Domain::ChunkedMap *map, Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager, OverlaySpriteCache *overlay_cache,
    const Services::ViewSettings &settings, bool show_spawns,
    bool show_creatures, const glm::vec2 &camera_pos,
    const glm::vec2 &viewport_pos, const glm::vec2 &viewport_size, int floor,
    float zoom) {
  if (!map || !collector)
    return;

  float tile_size_px = TILE_SIZE * zoom;

  // First pass: Render spawn selection highlights and radius borders
  // (Spawn center badges are rendered on GPU in SpawnTintPass.)
  // Only if show_spawns is enabled
  if (show_spawns) {
    for (const auto &entry : collector->spawns) {
      if (!entry.tile || !entry.tile->hasSpawn())
        continue;

      const Domain::Position &spawn_pos = entry.tile->getPosition();
      if (spawn_pos.z != floor)
        continue;

      // Selection highlight: yellow border when spawn is selected
      if (selection_provider_ && selection_provider_->isSpawnSelected(spawn_pos)) {
        glm::vec2 screen_pos = Utils::tileToScreen(
            spawn_pos, camera_pos, viewport_pos, viewport_size, zoom);
        draw_list->AddRect(ImVec2(screen_pos.x - 2, screen_pos.y - 2),
                           ImVec2(screen_pos.x + tile_size_px + 2,
                                  screen_pos.y + tile_size_px + 2),
                           IM_COL32(255, 255, 0, 255), 4.0f, 0, 3.0f);
      }
    }

    // Render spawn RADIUS BORDERS using spawn_radii (may include spawns outside
    // viewport whose radius extends into the visible area)
    if (settings.show_spawn_radius) {
      for (const auto &spawn_entry : collector->spawn_radii) {
        if (spawn_entry.floor != floor)
          continue;

        // Create position from spawn_radii entry
        Domain::Position spawn_pos(spawn_entry.center_x, spawn_entry.center_y,
                                   spawn_entry.floor);
        int32_t display_radius = spawn_entry.radius;
        if (const Domain::Tile *spawn_tile = map->getTile(spawn_pos)) {
          if (const Domain::Spawn *spawn = spawn_tile->getSpawn()) {
            display_radius = std::max(
                display_radius, std::max(spawn->radius, spawn->npc_radius));
          }
        }

        // Render solid border around spawn radius + Creature Count Badge
        renderRadiusBorder(draw_list, spawn_pos, display_radius, camera_pos,
                           viewport_pos, viewport_size, zoom,
                           spawn_entry.creature_count);
      }
    }
  }

  // Calculate visible tile range from viewport
  int tiles_x = static_cast<int>(std::ceil(viewport_size.x / tile_size_px)) + 2;
  int tiles_y = static_cast<int>(std::ceil(viewport_size.y / tile_size_px)) + 2;
  int start_x = static_cast<int>(camera_pos.x) - tiles_x / 2 - 1;
  int start_y = static_cast<int>(camera_pos.y) - tiles_y / 2 - 1;
  int end_x = start_x + tiles_x + 2;
  int end_y = start_y + tiles_y + 2;

  // Creature sprites are rendered via the GPU pipeline in TileRenderer;
  // SpawnLabelOverlay draws name labels aligned with tile floor parallax.
  if (show_creatures && client_data) {
    for (int y = start_y; y < end_y; ++y) {
      for (int x = start_x; x < end_x; ++x) {
        Domain::Position pos(x, y, floor);
        auto *tile = map->getTile(pos);
        if (!tile || !tile->hasCreature())
          continue;

        Domain::Creature *creature = tile->getCreature();
        if (!creature)
          continue;

        glm::vec2 screen_pos = Utils::tileToScreen(
            pos, camera_pos, viewport_pos, viewport_size, zoom);

        bool should_show_name =
            !is_lod_active_ || LODPolicy::SHOW_CREATURE_NAMES;

        if (should_show_name) {
          glm::vec2 center(screen_pos.x + tile_size_px / 2.0f,
                           screen_pos.y + tile_size_px / 2.0f);
          outfit_renderer_.renderName(draw_list, creature->name, center,
                                      tile_size_px, zoom);
        }
      }
    }
  }
}

void SpawnLabelOverlay::renderRadiusBorder(
    ImDrawList *draw_list, const Domain::Position &spawn_pos, int radius,
    const glm::vec2 &camera_pos, const glm::vec2 &viewport_pos,
    const glm::vec2 &viewport_size, float zoom,
    int creature_count) { // Added creature_count param
  if (radius <= 0)
    return;

  float tile_size = TILE_SIZE * zoom;

  // Calculate top-left corner of spawn radius area
  Domain::Position top_left(spawn_pos.x - radius, spawn_pos.y - radius,
                            spawn_pos.z);
  glm::vec2 screen_top_left = Utils::tileToScreen(
      top_left, camera_pos, viewport_pos, viewport_size, zoom);

  // Calculate the full width/height of the radius box (diameter + 1 for center
  // tile)
  float box_width = (radius * 2 + 1) * tile_size;
  float box_height = (radius * 2 + 1) * tile_size;

  // Draw solid border around the entire radius area (Purple)
  draw_list->AddRect(
      ImVec2(screen_top_left.x, screen_top_left.y),
      ImVec2(screen_top_left.x + box_width, screen_top_left.y + box_height),
      Config::Colors::SPAWN_RADIUS_BORDER, 0.0f, 0,
      Config::Colors::SPAWN_RADIUS_BORDER_WIDTH);

  // Render Creature Count Badge if count > 0
  if (creature_count > 0 && (!is_lod_active_ || LODPolicy::SHOW_SPAWN_LABELS)) {
    std::string count_str = std::format("{}", creature_count);
    const char *text = count_str.c_str();

    // Use standardized Title role (+2 pt) for count badge visibility
    UI::Typography::ScopedFont badge_font(UI::Typography::Role::Title);
    ImVec2 textSize = ImGui::CalcTextSize(text);

    float badge_pad_x = Config::Colors::SPAWN_BADGE_PADDING_X;
    float badge_pad_y = Config::Colors::SPAWN_BADGE_PADDING_Y;

    // Bottom-Right corner position
    float badge_width = textSize.x + (badge_pad_x * 2);
    float badge_height = textSize.y + (badge_pad_y * 2);

    float badge_x = screen_top_left.x + box_width - badge_width;
    float badge_y = screen_top_left.y + box_height - badge_height;

    ImVec2 badge_min(badge_x, badge_y);
    ImVec2 badge_max(screen_top_left.x + box_width,
                     screen_top_left.y + box_height);

    draw_list->AddRectFilled(badge_min, badge_max,
                             Config::Colors::SPAWN_BADGE_BG);

    draw_list->AddText(ImVec2(badge_x + badge_pad_x, badge_y + badge_pad_y),
                       Config::Colors::SPAWN_BADGE_TEXT, text);
  }
}

} // namespace Rendering
} // namespace MapEditor
