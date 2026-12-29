#include "ZoneOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Zones/IZoneStore.h"
#include <algorithm>
#include <variant>

namespace MapEditor::Rendering {

bool ZoneOverlay::shouldRender(const ZoneOverlayVisibility &vis,
                               float zoom) noexcept {
  return vis.map_has_zones && (vis.show_zones || vis.is_zone_brush_active) &&
         !vis.show_as_minimap && zoom >= 0.1f;
}

void ZoneOverlay::render(ImDrawList *draw_list,
                         const Domain::ICoordinateTransformer &camera,
                         const Domain::ChunkedMap *map, int16_t floor,
                         bool show_zones, bool show_zone_borders) {
  if (!draw_list || !map ||
      !shouldRender({.map_has_zones = true,
                     .show_zones = show_zones,
                     .is_zone_brush_active = false,
                     .show_as_minimap = false},
                    camera.getZoom())) {
    return;
  }
  const auto *store = map->getZoneStore();
  if (!store || store->empty()) {
    return;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl = camera.screenToTile(vp_pos);
  const Domain::Position br = camera.screenToTile(vp_pos + vp_size);

  const int32_t min_x = std::max<int32_t>(0, std::min(tl.x, br.x) - 1);
  const int32_t max_x = std::min<int32_t>(65535, std::max(tl.x, br.x) + 1);
  const int32_t min_y = std::max<int32_t>(0, std::min(tl.y, br.y) - 1);
  const int32_t max_y = std::min<int32_t>(65535, std::max(tl.y, br.y) + 1);

  primitives_.clear();
  store->collectOverlayPrimitivesForActiveZone(
      min_x, min_y, max_x, max_y, floor, active_zone_id_, primitives_);
  if (primitives_.empty()) {
    return;
  }

  const float tile_px = Config::Rendering::TILE_SIZE * camera.getZoom();

  for (const auto &prim : primitives_) {
    std::visit(
        [&](const auto &p) {
          using T = std::decay_t<decltype(p)>;
          if constexpr (std::is_same_v<T, Domain::TileCellOverlayPrimitive>) {
            const glm::vec2 s = camera.tileToScreen(p.pos);
            const ImVec2 a(s.x, s.y);
            const ImVec2 b(s.x + tile_px, s.y + tile_px);
            const ImU32 fill1 = IM_COL32(p.r, p.g, p.b, p.a);
            if (p.has_secondary) {
              const float mid_y = s.y + tile_px * 0.5f;
              const ImU32 fill2 = IM_COL32(p.r2, p.g2, p.b2, p.a);
              draw_list->AddRectFilled(a, ImVec2(b.x, mid_y), fill1);
              draw_list->AddRectFilled(ImVec2(a.x, mid_y), b, fill2);
            } else {
              draw_list->AddRectFilled(a, b, fill1);
            }
            if (show_zone_borders && p.border_mask != 0 && tile_px >= 6.0f) {
              const ImU32 edge =
                  IM_COL32(p.r, p.g, p.b, p.is_active ? 255 : 190);
              const float thick = p.is_active ? 2.5f : 2.0f;
              if (p.border_mask & 1u)
                draw_list->AddLine(a, ImVec2(b.x, a.y), edge, thick);
              if (p.border_mask & 2u)
                draw_list->AddLine(ImVec2(a.x, b.y), b, edge, thick);
              if (p.border_mask & 4u)
                draw_list->AddLine(a, ImVec2(a.x, b.y), edge, thick);
              if (p.border_mask & 8u)
                draw_list->AddLine(ImVec2(b.x, a.y), b, edge, thick);
            }
          } else if constexpr (std::is_same_v<
                                   T, Domain::RectRegionOverlayPrimitive>) {
            const glm::vec2 s0 = camera.tileToScreen(p.min_pos);
            const glm::vec2 s1 = camera.tileToScreen(p.max_pos);
            const ImVec2 a(std::min(s0.x, s1.x), std::min(s0.y, s1.y));
            const ImVec2 b(std::max(s0.x, s1.x) + tile_px,
                           std::max(s0.y, s1.y) + tile_px);
            draw_list->AddRectFilled(a, b, IM_COL32(p.r, p.g, p.b, p.a));
            draw_list->AddRect(a, b, IM_COL32(p.r, p.g, p.b, 220), 0.0f, 0,
                               1.5f);
            if (!p.label.empty()) {
              const ImVec2 ts = ImGui::CalcTextSize(p.label.c_str());
              const ImVec2 center((a.x + b.x - ts.x) * 0.5f,
                                  (a.y + b.y - ts.y) * 0.5f);
              draw_list->AddText(center, IM_COL32(255, 255, 255, 255),
                                 p.label.c_str());
            }
          } else if constexpr (std::is_same_v<
                                   T, Domain::PolygonRegionOverlayPrimitive>) {
            if (p.vertices.size() < 3) {
              return;
            }
            poly_points_.clear();
            poly_points_.reserve(p.vertices.size());
            float cx = 0.0f;
            float cy = 0.0f;
            for (const auto &[vx, vy] : p.vertices) {
              const glm::vec2 s =
                  camera.tileToScreen(Domain::Position{vx, vy, p.floor});
              poly_points_.emplace_back(s.x, s.y);
              cx += s.x;
              cy += s.y;
            }
            draw_list->AddConvexPolyFilled(
                poly_points_.data(), static_cast<int>(poly_points_.size()),
                IM_COL32(p.r, p.g, p.b, p.a));
            draw_list->AddPolyline(poly_points_.data(),
                                   static_cast<int>(poly_points_.size()),
                                   IM_COL32(p.r, p.g, p.b, 220),
                                   ImDrawFlags_Closed, 1.5f);
            if (!p.label.empty()) {
              const float n = static_cast<float>(poly_points_.size());
              const ImVec2 ts = ImGui::CalcTextSize(p.label.c_str());
              draw_list->AddText(
                  ImVec2(cx / n - ts.x * 0.5f, cy / n - ts.y * 0.5f),
                  IM_COL32(255, 255, 255, 255), p.label.c_str());
            }
          } else if constexpr (std::is_same_v<
                                   T, Domain::ZoneClusterLabelPrimitive>) {
            if (p.text.empty() || tile_px < 10.0f) {
              return;
            }
            const glm::vec2 s = camera.tileToScreen(p.pos);
            const ImVec2 ts = ImGui::CalcTextSize(p.text.c_str());
            const ImVec2 pos(s.x + (tile_px - ts.x) * 0.5f,
                             s.y + (tile_px - ts.y) * 0.5f);
            const ImVec2 pMin(pos.x - 4.0f, pos.y - 2.0f);
            const ImVec2 pMax(pos.x + ts.x + 4.0f, pos.y + ts.y + 2.0f);
            draw_list->AddRectFilled(pMin, pMax, IM_COL32(18, 18, 22, 205),
                                     3.0f);
            draw_list->AddRect(pMin, pMax, IM_COL32(p.r, p.g, p.b, 180), 3.0f,
                               0, 1.0f);
            draw_list->AddText(pos, IM_COL32(p.r, p.g, p.b, p.a),
                               p.text.c_str());
          }
        },
        prim);
  }
}

} // namespace MapEditor::Rendering
