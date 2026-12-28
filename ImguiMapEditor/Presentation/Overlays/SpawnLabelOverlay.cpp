#include "SpawnLabelOverlay.h"
#include "Domain/Spawn.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Utils/CoordUtils.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <format>
#include <string>

namespace MapEditor {
namespace Rendering {

void SpawnLabelOverlay::renderFromCollector(
    ImDrawList *draw_list, const OverlayCollector *collector,
    Domain::ChunkedMap *map, const Services::ViewSettings &settings,
    bool show_spawns, const glm::vec2 &camera_pos,
    const glm::vec2 &viewport_pos, const glm::vec2 &viewport_size, int floor,
    float zoom) {
  if (!draw_list || !map || !collector || !show_spawns)
    return;

  const float tile_size_px = TILE_SIZE * zoom;

  // Render Classic spawn selection highlights (suppressed in Modern mode where
  // CommittedSelectionOverlay renders unified spawn highlights).
  // (Spawn center badges are rendered on GPU in SpawnTintPass.)
  if (classic_selection_shade_ && selection_provider_) {
    for (const auto &entry : collector->spawns) {
      if (!entry.tile || !entry.tile->hasSpawn())
        continue;

      const Domain::Position &spawn_pos = entry.tile->getPosition();
      if (spawn_pos.z != floor)
        continue;

      // Selection highlight: yellow border when spawn is selected
      if (selection_provider_->isSpawnSelected(spawn_pos)) {
        const glm::vec2 screen_pos = Utils::tileToScreen(
            spawn_pos, camera_pos, viewport_pos, viewport_size, zoom);
        draw_list->AddRect(ImVec2(screen_pos.x - 2, screen_pos.y - 2),
                           ImVec2(screen_pos.x + tile_size_px + 2,
                                  screen_pos.y + tile_size_px + 2),
                           IM_COL32(255, 255, 0, 255), 4.0f, 3.0f,
                           ImDrawFlags_None);
      }
    }
  }

  // Render spawn RADIUS BORDERS using spawn_radii (may include spawns outside
  // viewport whose radius extends into the visible area)
  if (settings.show_spawn_radius) {
    for (const auto &spawn_entry : collector->spawn_radii) {
      if (spawn_entry.floor != floor || spawn_entry.radius <= 0)
        continue;

      const Domain::Position spawn_pos(spawn_entry.center_x,
                                       spawn_entry.center_y, spawn_entry.floor);
      const bool inset_for_dual =
          spawn_entry.is_npc && !spawn_entry.draw_center_indicator;

      // Render solid border around spawn radius + Creature Count Badge
      renderRadiusBorder(draw_list, spawn_pos, spawn_entry.radius, camera_pos,
                         viewport_pos, viewport_size, zoom,
                         spawn_entry.creature_count, spawn_entry.is_npc,
                         inset_for_dual);
    }
  }
}

void SpawnLabelOverlay::renderRadiusBorder(
    ImDrawList *draw_list, const Domain::Position &spawn_pos, int radius,
    const glm::vec2 &camera_pos, const glm::vec2 &viewport_pos,
    const glm::vec2 &viewport_size, float zoom, int creature_count, bool is_npc,
    bool inset_for_dual) {
  if (radius <= 0)
    return;

  const float tile_size = TILE_SIZE * zoom;

  // Calculate top-left corner of spawn radius area
  const Domain::Position top_left(spawn_pos.x - radius, spawn_pos.y - radius,
                                  spawn_pos.z);
  const glm::vec2 screen_top_left = Utils::tileToScreen(
      top_left, camera_pos, viewport_pos, viewport_size, zoom);

  // Calculate the full width/height of the radius box (diameter + 1 for center
  // tile)
  const float box_width = (radius * 2 + 1) * tile_size;
  const float box_height = (radius * 2 + 1) * tile_size;
  const float inset = inset_for_dual ? 2.5f : 0.0f;

  const ImU32 border_color = is_npc ? Config::Colors::NPC_SPAWN_RADIUS_BORDER
                                    : Config::Colors::SPAWN_RADIUS_BORDER;
  const ImU32 badge_bg = is_npc ? Config::Colors::NPC_SPAWN_BADGE_BG
                                : Config::Colors::SPAWN_BADGE_BG;

  // Draw solid border around the entire radius area (Magenta=Monster, Orange=NPC)
  draw_list->AddRect(
      ImVec2(screen_top_left.x + inset, screen_top_left.y + inset),
      ImVec2(screen_top_left.x + box_width - inset,
             screen_top_left.y + box_height - inset),
      border_color, 0.0f, Config::Colors::SPAWN_RADIUS_BORDER_WIDTH,
      ImDrawFlags_None);

  // Render Creature Count Badge if count > 0
  if (creature_count > 0 && (!is_lod_active_ || LODPolicy::SHOW_SPAWN_LABELS)) {
    const std::string count_str = std::format("{}", creature_count);
    const char *text = count_str.c_str();

    // Use standardized Title role (+2 pt) for count badge visibility
    UI::Typography::ScopedFont badge_font(UI::Typography::Role::Title);
    const ImVec2 textSize = ImGui::CalcTextSize(text);

    const float badge_pad_x = Config::Colors::SPAWN_BADGE_PADDING_X;
    const float badge_pad_y = Config::Colors::SPAWN_BADGE_PADDING_Y;

    const float badge_width = textSize.x + (badge_pad_x * 2);
    const float badge_height = textSize.y + (badge_pad_y * 2);

    // Dual shared-center NPC badge anchors bottom-left so it never occludes Monster badge
    const float badge_x = inset_for_dual
                              ? (screen_top_left.x + inset)
                              : (screen_top_left.x + box_width - badge_width);
    const float badge_y =
        screen_top_left.y + box_height - inset - badge_height;

    const ImVec2 badge_min(badge_x, badge_y);
    const ImVec2 badge_max(badge_x + badge_width, badge_y + badge_height);

    draw_list->AddRectFilled(badge_min, badge_max, badge_bg);

    draw_list->AddText(ImVec2(badge_x + badge_pad_x, badge_y + badge_pad_y),
                       Config::Colors::SPAWN_BADGE_TEXT, text);
  }
}

} // namespace Rendering
} // namespace MapEditor
