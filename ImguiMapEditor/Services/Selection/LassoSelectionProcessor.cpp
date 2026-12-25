#include "Services/Selection/LassoSelectionProcessor.h"

#include "Core/Config.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MapEditor::Services::Selection {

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

void rasterizeLassoHitMask(std::span<const glm::vec2> polygon_points,
                           const glm::vec2 &base_origin, int32_t grid_w,
                           int32_t grid_h, float tile_size_screen,
                           std::vector<uint8_t> &hit_mask) {
  hit_mask.assign(static_cast<size_t>(grid_w) * static_cast<size_t>(grid_h),
                  0u);
  std::vector<float> crossings;
  crossings.reserve(64);
  const float inv_tile = 1.0f / tile_size_screen;

  auto markScanline = [&](int32_t ry, float sample_y, bool also_prev_row) {
    crossings.clear();
    for (size_t i = 0, j = polygon_points.size() - 1;
         i < polygon_points.size(); j = i++) {
      const glm::vec2 &pi = polygon_points[i];
      const glm::vec2 &pj = polygon_points[j];
      if ((pi.y > sample_y) != (pj.y > sample_y)) {
        crossings.push_back(
            (pj.x - pi.x) * (sample_y - pi.y) / (pj.y - pi.y) + pi.x);
      }
    }
    if (crossings.size() < 2u) {
      return;
    }
    std::sort(crossings.begin(), crossings.end());
    uint8_t *row_ptr =
        hit_mask.data() + static_cast<size_t>(ry) * static_cast<size_t>(grid_w);
    uint8_t *prev_ptr =
        (also_prev_row && ry > 0)
            ? (hit_mask.data() +
               static_cast<size_t>(ry - 1) * static_cast<size_t>(grid_w))
            : nullptr;
    for (size_t k = 0; k + 1u < crossings.size(); k += 2u) {
      const int32_t rx0 = std::max<int32_t>(
          0, static_cast<int32_t>(
                 std::floor((crossings[k] - base_origin.x) * inv_tile)));
      const int32_t rx1 = std::min<int32_t>(
          grid_w - 1,
          static_cast<int32_t>(
              std::floor((crossings[k + 1u] - base_origin.x) * inv_tile)));
      for (int32_t rx = rx0; rx <= rx1; ++rx) {
        row_ptr[rx] = 1u;
        if (prev_ptr) {
          prev_ptr[rx] = 1u;
        }
      }
    }
  };

  for (int32_t ry = 0; ry < grid_h; ++ry) {
    const float ty0 = base_origin.y + static_cast<float>(ry) * tile_size_screen;
    markScanline(ry, ty0 + tile_size_screen * 0.5f, false);
    markScanline(ry, ty0, true);
    if (ry + 1 == grid_h) {
      markScanline(ry, ty0 + tile_size_screen, false);
    }
  }

  // Mark tiles containing vertices or intersected by polygon edges.
  for (size_t i = 0, j = polygon_points.size() - 1; i < polygon_points.size();
       j = i++) {
    const glm::vec2 &p0 = polygon_points[j];
    const glm::vec2 &p1 = polygon_points[i];
    const int32_t rx0 = std::max<int32_t>(
        0, static_cast<int32_t>(
               std::floor((std::min(p0.x, p1.x) - base_origin.x) * inv_tile)));
    const int32_t rx1 = std::min<int32_t>(
        grid_w - 1,
        static_cast<int32_t>(
            std::floor((std::max(p0.x, p1.x) - base_origin.x) * inv_tile)));
    const int32_t ry0 = std::max<int32_t>(
        0, static_cast<int32_t>(
               std::floor((std::min(p0.y, p1.y) - base_origin.y) * inv_tile)));
    const int32_t ry1 = std::min<int32_t>(
        grid_h - 1,
        static_cast<int32_t>(
            std::floor((std::max(p0.y, p1.y) - base_origin.y) * inv_tile)));
    for (int32_t ry = ry0; ry <= ry1; ++ry) {
      const float ty0 =
          base_origin.y + static_cast<float>(ry) * tile_size_screen;
      const float ty1 = ty0 + tile_size_screen;
      for (int32_t rx = rx0; rx <= rx1; ++rx) {
        uint8_t &cell = hit_mask[static_cast<size_t>(ry) *
                                     static_cast<size_t>(grid_w) +
                                 static_cast<size_t>(rx)];
        if (cell != 0u) {
          continue;
        }
        const float tx0 =
            base_origin.x + static_cast<float>(rx) * tile_size_screen;
        const float tx1 = tx0 + tile_size_screen;
        if ((p1.x >= tx0 && p1.x <= tx1 && p1.y >= ty0 && p1.y <= ty1) ||
            segmentsIntersect(p0, p1, {tx0, ty0}, {tx1, ty0}) ||
            segmentsIntersect(p0, p1, {tx1, ty0}, {tx1, ty1}) ||
            segmentsIntersect(p0, p1, {tx1, ty1}, {tx0, ty1}) ||
            segmentsIntersect(p0, p1, {tx0, ty1}, {tx0, ty0})) {
          cell = 1u;
        }
      }
    }
  }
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
    Core::IMapDocumentView *document, Core::ISessionHistoryView *history,
    const Domain::ICoordinateTransformer &camera,
    const Domain::SelectionSettings *selection_settings,
    std::span<const glm::vec2> polygon_points, SelectionMode mode,
    const Services::ViewSettings *view_settings,
    const Services::ClientDataService *client_data) {
  if (!document || !history || !document->getMap()) {
    return;
  }
  const Services::ViewSettings *effective_view =
      view_settings ? view_settings : document->getViewSettings();
  const Services::ClientDataService *effective_client =
      client_data ? client_data : document->getClientData();
  process(document->getMap(), history->getSelectionService(), camera,
          selection_settings, polygon_points, mode, effective_view,
          effective_client);
}

void LassoSelectionProcessor::process(
    Domain::ChunkedMap *map, SelectionService &selection_service,
    const Domain::ICoordinateTransformer &camera,
    const Domain::SelectionSettings *selection_settings,
    std::span<const glm::vec2> polygon_points, SelectionMode mode,
    const Services::ViewSettings *view_settings,
    const Services::ClientDataService * /*client_data*/) {
  if (!map || polygon_points.size() < 3) {
    return;
  }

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
      view_settings ? view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      view_settings ? view_settings->floor_visibility_mode
                    : Core::FloorVisibilityMode::ClientVisible;

  const auto floor_range =
      getFloorRange(scope, current_floor, show_all_floors, vis_mode);
  const auto filter = buildSelectionFilter(view_settings);
  const float tile_size_screen =
      camera.getZoom() * Config::Rendering::TILE_SIZE;

  SelectionService::BatchScope batch(selection_service);
  if (mode == SelectionMode::Replace) {
    selection_service.clear();
  }

  std::vector<Domain::Chunk *> chunks;
  std::vector<Domain::Position> subtract_positions;

  for (int16_t z = floor_range.start_z; z >= floor_range.end_z; --z) {
    const int32_t shift =
        getCompensatedFloorShift(current_floor, z, scope, compensated);
    const int32_t edge_pad =
        (current_floor < Config::Map::GROUND_LAYER && shift < 0) ? -shift : 0;
    const int32_t f_min_x = b_min_x + shift;
    const int32_t f_max_x = b_max_x + shift + edge_pad;
    const int32_t f_min_y = b_min_y + shift;
    const int32_t f_max_y = b_max_y + shift + edge_pad;

    const glm::vec2 base_origin = camera.tileToScreen(
        Domain::Position{f_min_x - shift, f_min_y - shift, current_floor});
    if (f_max_x < f_min_x || f_max_y < f_min_y || tile_size_screen <= 0.0f) {
      continue;
    }
    const uint64_t span_w =
        static_cast<uint64_t>(static_cast<int64_t>(f_max_x) - f_min_x) + 1u;
    const uint64_t span_h =
        static_cast<uint64_t>(static_cast<int64_t>(f_max_y) - f_min_y) + 1u;
    constexpr uint64_t kMaxHitMaskCells = 4'194'304ull; // 4 MB max
    const bool use_hit_mask =
        (span_h != 0u && span_w <= kMaxHitMaskCells / span_h);
    const int32_t grid_w = use_hit_mask ? static_cast<int32_t>(span_w) : 0;
    const int32_t grid_h = use_hit_mask ? static_cast<int32_t>(span_h) : 0;

    std::vector<uint8_t> hit_mask;
    if (use_hit_mask) {
      rasterizeLassoHitMask(polygon_points, base_origin, grid_w, grid_h,
                            tile_size_screen, hit_mask);
    }

    auto isTileHit = [&](const Domain::Position &tile_pos) noexcept -> bool {
      const int64_t rx = static_cast<int64_t>(tile_pos.x) - f_min_x;
      const int64_t ry = static_cast<int64_t>(tile_pos.y) - f_min_y;
      if (rx < 0 || ry < 0 || static_cast<uint64_t>(rx) >= span_w ||
          static_cast<uint64_t>(ry) >= span_h) {
        return false;
      }
      if (!use_hit_mask) {
        const glm::vec2 tl(
            base_origin.x + static_cast<float>(rx) * tile_size_screen,
            base_origin.y + static_cast<float>(ry) * tile_size_screen);
        return doesTileIntersectPolygon(tl, tile_size_screen, polygon_points);
      }
      return hit_mask[static_cast<size_t>(ry) * static_cast<size_t>(grid_w) +
                      static_cast<size_t>(rx)] != 0u;
    };

    if (mode == SelectionMode::Subtract) {
      subtract_positions.clear();
      selection_service.forEachPositionOnFloor(z, [&](const Domain::Position &p) {
        if (isTileHit(p)) {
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
      if (!chunk || chunk->isEmpty()) {
        continue;
      }
      const int32_t lx0 = std::max<int32_t>(0, f_min_x - chunk->world_x);
      const int32_t ly0 = std::max<int32_t>(0, f_min_y - chunk->world_y);
      const int32_t lx1 =
          std::min<int32_t>(Domain::Chunk::SIZE, f_max_x - chunk->world_x + 1);
      const int32_t ly1 =
          std::min<int32_t>(Domain::Chunk::SIZE, f_max_y - chunk->world_y + 1);
      for (int32_t ly = ly0; ly < ly1; ++ly) {
        for (int32_t lx = lx0; lx < lx1; ++lx) {
          const Domain::Tile *tile = chunk->getTileUnsafe(lx, ly);
          if (!tile) continue;
          if (isTileHit(tile->getPosition())) {
            selection_service.addTileEntities(tile, filter);
          }
        }
      }
    }
  }
}

} // namespace MapEditor::Services::Selection
