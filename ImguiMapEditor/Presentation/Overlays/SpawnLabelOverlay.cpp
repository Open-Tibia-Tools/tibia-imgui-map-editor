#include "SpawnLabelOverlay.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "UI/Core/Typography.h"
#include "Utils/StackFormat.h"
#include <array>
#include <string_view>

namespace MapEditor {
namespace Rendering {

void SpawnLabelOverlay::renderFromCollector(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const OverlayCollector *collector, const Services::ViewSettings &settings,
    bool show_spawns) {
  if (!draw_list || !collector || !show_spawns) {
    return;
  }

  const int floor = camera.getCurrentFloor();
  if (!(camera.getZoom() > 0.0f)) {
    return;
  }

  // Render spawn RADIUS BORDERS using spawn_radii (may include spawns outside
  // viewport whose radius extends into the visible area)
  if (settings.show_spawn_radius) {
    for (const auto &spawn_entry : collector->spawn_radii) {
      if (spawn_entry.floor != floor || spawn_entry.radius <= 0) {
        continue;
      }

      const Domain::Position spawn_pos(spawn_entry.center_x,
                                       spawn_entry.center_y, spawn_entry.floor);
      const bool inset_for_dual =
          spawn_entry.is_npc && !spawn_entry.draw_center_indicator;

      // Render solid border around spawn radius + Creature Count Badge
      renderRadiusBorder(draw_list, camera, spawn_pos, spawn_entry.radius,
                         spawn_entry.creature_count, spawn_entry.is_npc,
                         inset_for_dual);
    }
  }
}

void SpawnLabelOverlay::renderRadiusBorder(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::Position &spawn_pos, int radius, int creature_count,
    bool is_npc, bool inset_for_dual) {
  if (radius <= 0) {
    return;
  }

  const float tile_size = TILE_SIZE * camera.getZoom();

  // Calculate top-left corner of spawn radius area using camera SSoT parallax
  const Domain::Position top_left(spawn_pos.x - radius, spawn_pos.y - radius,
                                  spawn_pos.z);
  const glm::vec2 screen_top_left = camera.tileToScreen(top_left);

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
    std::array<char, 16> count_buf{};
    const std::string_view count_sv =
        MapEditor::Utils::formatToStack(count_buf, "{}", creature_count);
    const char *text_begin = count_sv.data();
    const char *text_end = text_begin + count_sv.size();

    // Use standardized Title role (+2 pt) for count badge visibility
    UI::Typography::ScopedFont badge_font(UI::Typography::Role::Title);
    const ImVec2 textSize = ImGui::CalcTextSize(text_begin, text_end);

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
                       Config::Colors::SPAWN_BADGE_TEXT, text_begin, text_end);
  }
}

} // namespace Rendering
} // namespace MapEditor
