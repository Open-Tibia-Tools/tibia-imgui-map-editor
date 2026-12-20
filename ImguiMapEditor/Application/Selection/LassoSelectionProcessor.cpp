#include "LassoSelectionProcessor.h"
#include "Application/EditorSession.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MapEditor::Application::Selection {

namespace {

float cross2d(const glm::vec2 &a, const glm::vec2 &b,
              const glm::vec2 &c) noexcept {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool onSegment(const glm::vec2 &a, const glm::vec2 &b,
               const glm::vec2 &p) noexcept {
  constexpr float kEps = 1e-4f;
  return p.x >= std::min(a.x, b.x) - kEps && p.x <= std::max(a.x, b.x) + kEps &&
         p.y >= std::min(a.y, b.y) - kEps && p.y <= std::max(a.y, b.y) + kEps;
}

bool segmentsIntersect(const glm::vec2 &a, const glm::vec2 &b,
                       const glm::vec2 &c, const glm::vec2 &d) noexcept {
  constexpr float kEps = 1e-5f;
  const float d1 = cross2d(a, b, c);
  const float d2 = cross2d(a, b, d);
  const float d3 = cross2d(c, d, a);
  const float d4 = cross2d(c, d, b);

  if (((d1 > kEps && d2 < -kEps) || (d1 < -kEps && d2 > kEps)) &&
      ((d3 > kEps && d4 < -kEps) || (d3 < -kEps && d4 > kEps))) {
    return true;
  }

  if (std::abs(d1) <= kEps && onSegment(a, b, c)) return true;
  if (std::abs(d2) <= kEps && onSegment(a, b, d)) return true;
  if (std::abs(d3) <= kEps && onSegment(c, d, a)) return true;
  if (std::abs(d4) <= kEps && onSegment(c, d, b)) return true;

  return false;
}

} // namespace

bool LassoSelectionProcessor::isPointInPolygon(
    const glm::vec2 &point, std::span<const glm::vec2> polygon) noexcept {
  if (polygon.size() < 3) {
    return false;
  }

  int crossings = 0;
  for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
    if ((polygon[i].y > point.y) != (polygon[j].y > point.y)) {
      const float x = (polygon[j].x - polygon[i].x) *
                          (point.y - polygon[i].y) /
                          (polygon[j].y - polygon[i].y) +
                      polygon[i].x;
      if (point.x < x) {
        ++crossings;
      }
    }
  }
  return (crossings & 1) == 1;
}

bool LassoSelectionProcessor::doesTileIntersectPolygon(
    const glm::vec2 &tile_tl, float tile_size,
    std::span<const glm::vec2> polygon) noexcept {
  const float min_x = tile_tl.x;
  const float min_y = tile_tl.y;
  const float max_x = tile_tl.x + tile_size;
  const float max_y = tile_tl.y + tile_size;

  // 1) Center point inside polygon
  const glm::vec2 center(min_x + tile_size * 0.5f, min_y + tile_size * 0.5f);
  if (isPointInPolygon(center, polygon)) {
    return true;
  }

  // 2) Any of the 4 tile corners inside polygon
  const std::array<glm::vec2, 4> corners = {{
      {min_x, min_y},
      {max_x, min_y},
      {max_x, max_y},
      {min_x, max_y},
  }};
  for (const auto &corner : corners) {
    if (isPointInPolygon(corner, polygon)) {
      return true;
    }
  }

  // 3) Any polygon vertex inside the tile rectangle
  for (const auto &pt : polygon) {
    if (pt.x >= min_x && pt.x <= max_x && pt.y >= min_y && pt.y <= max_y) {
      return true;
    }
  }

  // 4) Any polygon edge intersecting any of the 4 tile edges
  for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
    const glm::vec2 &p0 = polygon[j];
    const glm::vec2 &p1 = polygon[i];
    // Quick segment AABB reject
    if (std::max(p0.x, p1.x) < min_x || std::min(p0.x, p1.x) > max_x ||
        std::max(p0.y, p1.y) < min_y || std::min(p0.y, p1.y) > max_y) {
      continue;
    }
    for (size_t e = 0; e < 4; ++e) {
      if (segmentsIntersect(p0, p1, corners[e], corners[(e + 1) & 3u])) {
        return true;
      }
    }
  }

  return false;
}

void LassoSelectionProcessor::process(
    AppLogic::EditorSession *session,
    const Domain::ICoordinateTransformer &camera,
    const Domain::SelectionSettings *selection_settings,
    std::span<const glm::vec2> polygon_points, SelectionMode mode,
    const Services::ViewSettings *view_settings,
    const Services::ClientDataService * /*client_data*/) {
  if (!session || !session->getMap() || polygon_points.size() < 3) {
    return;
  }

  Domain::ChunkedMap *map = session->getMap();
  auto &selection_service = session->getSelectionService();
  const Services::ViewSettings *effective_view =
      view_settings ? view_settings : session->getViewSettings();

  // Compute screen-space polygon bounding box
  float min_sx = polygon_points[0].x;
  float max_sx = polygon_points[0].x;
  float min_sy = polygon_points[0].y;
  float max_sy = polygon_points[0].y;
  for (const auto &pt : polygon_points.subspan(1)) {
    min_sx = std::min(min_sx, pt.x);
    max_sx = std::max(max_sx, pt.x);
    min_sy = std::min(min_sy, pt.y);
    max_sy = std::max(max_sy, pt.y);
  }

  const Domain::Position base_min = camera.screenToTile({min_sx, min_sy});
  const Domain::Position base_max = camera.screenToTile({max_sx, max_sy});
  const int32_t b_min_x = std::min(base_min.x, base_max.x) - 1;
  const int32_t b_max_x = std::max(base_min.x, base_max.x) + 1;
  const int32_t b_min_y = std::min(base_min.y, base_max.y) - 1;
  const int32_t b_max_y = std::max(base_min.y, base_max.y) + 1;

  const int16_t current_floor = static_cast<int16_t>(camera.getCurrentFloor());
  const Domain::SelectionFloorScope scope =
      selection_settings ? selection_settings->floor_scope
                         : Domain::SelectionFloorScope::CurrentFloor;
  const bool compensated =
      selection_settings ? selection_settings->compensated : true;
  const bool show_all_floors =
      effective_view ? effective_view->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      effective_view ? effective_view->floor_visibility_mode
                     : Core::FloorVisibilityMode::ClientVisible;

  const auto floor_range =
      AppLogic::getFloorRange(scope, current_floor, show_all_floors, vis_mode);
  const auto filter = AppLogic::buildSelectionFilter(effective_view);
  const float tile_size_screen =
      camera.getZoom() * Config::Rendering::TILE_SIZE;

  Services::Selection::SelectionService::BatchScope batch(selection_service);
  if (mode == SelectionMode::Replace) {
    selection_service.clear();
  }

  std::vector<Domain::Chunk *> chunks;
  std::vector<Domain::Position> subtract_positions;

  for (int16_t z = floor_range.start_z; z >= floor_range.end_z; --z) {
    const int32_t shift =
        AppLogic::getCompensatedFloorShift(current_floor, z, scope, compensated);
    const int32_t edge_pad =
        (current_floor < Config::Map::GROUND_LAYER && shift < 0) ? -shift : 0;
    const int32_t f_min_x = b_min_x + shift;
    const int32_t f_max_x = b_max_x + shift + edge_pad;
    const int32_t f_min_y = b_min_y + shift;
    const int32_t f_max_y = b_max_y + shift + edge_pad;

    auto projectTile = [&](const Domain::Position &tile_pos) -> glm::vec2 {
      return camera.tileToScreen(Domain::Position{
          tile_pos.x - shift, tile_pos.y - shift, current_floor});
    };

    if (mode == SelectionMode::Subtract) {
      subtract_positions.clear();
      selection_service.forEachPositionOnFloor(z, [&](const Domain::Position &p) {
        if (p.x < f_min_x || p.x > f_max_x || p.y < f_min_y || p.y > f_max_y) {
          return;
        }
        if (doesTileIntersectPolygon(projectTile(p), tile_size_screen,
                                     polygon_points)) {
          subtract_positions.push_back(p);
        }
      });
      for (const auto &p : subtract_positions) {
        selection_service.deselectAt(p, filter);
      }
      continue;
    }

    chunks.clear();
    map->getVisibleChunks(f_min_x, f_min_y, f_max_x, f_max_y, z, chunks);
    for (const Domain::Chunk *chunk : chunks) {
      if (!chunk) {
        continue;
      }
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) {
          return;
        }
        const Domain::Position &p = tile->getPosition();
        if (p.x < f_min_x || p.x > f_max_x || p.y < f_min_y || p.y > f_max_y) {
          return;
        }
        if (doesTileIntersectPolygon(projectTile(p), tile_size_screen,
                                     polygon_points)) {
          selection_service.addTileEntities(tile, filter);
        }
      });
    }
  }
}

} // namespace MapEditor::Application::Selection
