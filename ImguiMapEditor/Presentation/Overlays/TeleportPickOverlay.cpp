#include "Presentation/Overlays/TeleportPickOverlay.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "UI/Core/Typography.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] ImVec2 clampBadgePos(const glm::vec2 &vp_pos,
                                   const glm::vec2 &vp_size, float desired_x,
                                   float desired_y, float box_w, float box_h,
                                   float flip_above_y) noexcept {
  const float min_x = vp_pos.x + 4.0f;
  const float min_y = vp_pos.y + 4.0f;
  const float max_x = std::max(min_x, vp_pos.x + vp_size.x - box_w - 4.0f);
  const float max_y = std::max(min_y, vp_pos.y + vp_size.y - box_h - 4.0f);
  float y = desired_y;
  if (y > max_y && flip_above_y >= min_y) {
    y = flip_above_y;
  }
  return ImVec2(std::floor(std::clamp(desired_x, min_x, max_x)),
                std::floor(std::clamp(y, min_y, max_y)));
}

} // namespace

void TeleportPickOverlay::render(ImDrawList *draw_list,
                                 const Domain::ICoordinateTransformer &camera,
                                 const Domain::ChunkedMap *map,
                                 const glm::vec2 &mouse_pos) const {
  if (!draw_list) {
    return;
  }

  const float zoom = camera.getZoom();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  if (tile_px <= 0.5f) {
    return;
  }

  const Domain::Position tile_pos = camera.screenToTile(mouse_pos);
  const bool in_bounds =
      (map != nullptr) && MapEditor::Utils::isWithinMapBounds(*map, tile_pos) &&
      tile_pos.x <= Config::Map::MAX_SIZE && tile_pos.y <= Config::Map::MAX_SIZE;
  const Domain::Tile *tile = in_bounds ? map->getTile(tile_pos) : nullptr;
  const bool walkable =
      in_bounds && tile != nullptr && tile->hasGround() && !tile->isBlocking();

  // High-contrast tile state palette: cyan (walkable), amber (void/blocking), red (OOB)
  ImU32 fill_col = IM_COL32(74, 215, 255, 52);
  ImU32 outline_col = IM_COL32(82, 224, 255, 250);
  if (!in_bounds) {
    fill_col = IM_COL32(240, 82, 82, 56);
    outline_col = IM_COL32(250, 96, 96, 250);
  } else if (!walkable) {
    fill_col = IM_COL32(250, 190, 60, 52);
    outline_col = IM_COL32(255, 205, 75, 250);
  }
  constexpr ImU32 kHaloCol = IM_COL32(0, 0, 0, 210);

  const glm::vec2 screen_min = camera.tileToScreen(tile_pos);
  const ImVec2 rmin(std::floor(screen_min.x), std::floor(screen_min.y));
  const ImVec2 rmax(std::floor(screen_min.x + tile_px),
                    std::floor(screen_min.y + tile_px));
  const float cx = std::floor((rmin.x + rmax.x) * 0.5f);
  const float cy = std::floor((rmin.y + rmax.y) * 0.5f);

  // Subtle fill tint + crisp dark halo + bright highlight frame
  draw_list->AddRectFilled(rmin, rmax, fill_col);
  draw_list->AddRect(ImVec2(rmin.x - 1.0f, rmin.y - 1.0f),
                     ImVec2(rmax.x + 1.0f, rmax.y + 1.0f), kHaloCol, 0.0f, 0,
                     2.0f);
  draw_list->AddRect(rmin, rmax, outline_col, 0.0f, 0, 2.0f);

  // Crosshair ticks at edge midpoints so exact destination tile pops at any zoom
  const float outer_tick = std::clamp(tile_px * 0.28f, 4.0f, 10.0f);
  const float inner_tick = std::clamp(tile_px * 0.16f, 0.0f, 6.0f);
  auto drawTick = [&](ImVec2 a, ImVec2 b) {
    draw_list->AddLine(a, b, kHaloCol, 3.0f);
    draw_list->AddLine(a, b, outline_col, 1.5f);
  };
  drawTick(ImVec2(cx, rmin.y - outer_tick), ImVec2(cx, rmin.y + inner_tick));
  drawTick(ImVec2(cx, rmax.y - inner_tick), ImVec2(cx, rmax.y + outer_tick));
  drawTick(ImVec2(rmin.x - outer_tick, cy), ImVec2(rmin.x + inner_tick, cy));
  drawTick(ImVec2(rmax.x - inner_tick, cy), ImVec2(rmax.x + outer_tick, cy));

  // Small center reticle dot when tile is large enough
  if (tile_px >= 14.0f) {
    draw_list->AddCircleFilled(ImVec2(cx, cy), 2.5f, kHaloCol);
    draw_list->AddCircleFilled(ImVec2(cx, cy), 1.5f, outline_col);
  }

  // Compact coordinate label pill (zero heap allocations)
  std::array<char, 64> label_buf{};
  const auto fmt_res =
      in_bounds
          ? std::format_to_n(label_buf.data(), label_buf.size() - 1,
                             "{}, {}, {}", tile_pos.x, tile_pos.y, tile_pos.z)
          : std::format_to_n(label_buf.data(), label_buf.size() - 1,
                             "Out of bounds ({}, {}, {})", tile_pos.x,
                             tile_pos.y, tile_pos.z);
  *fmt_res.out = '\0';

  UI::Typography::ScopedFont small_font(UI::Typography::Role::Small);
  const ImVec2 txt_sz = ImGui::CalcTextSize(label_buf.data());
  constexpr float kPadX = 6.0f;
  constexpr float kPadY = 3.0f;
  const float box_w = txt_sz.x + kPadX * 2.0f;
  const float box_h = txt_sz.y + kPadY * 2.0f;

  const ImVec2 pill_pos = clampBadgePos(
      camera.getViewportPos(), camera.getViewportSize(),
      cx - box_w * 0.5f, rmax.y + outer_tick + 4.0f, box_w, box_h,
      rmin.y - outer_tick - box_h - 4.0f);
  const ImVec2 pill_max(pill_pos.x + box_w, pill_pos.y + box_h);

  draw_list->AddRectFilled(pill_pos, pill_max, IM_COL32(16, 18, 22, 224), 4.0f);
  draw_list->AddRect(pill_pos, pill_max, outline_col, 4.0f, 0, 1.0f);
  draw_list->AddText(ImVec2(pill_pos.x + kPadX, pill_pos.y + kPadY),
                     IM_COL32(245, 248, 252, 255), label_buf.data());
}

} // namespace MapEditor::Presentation
