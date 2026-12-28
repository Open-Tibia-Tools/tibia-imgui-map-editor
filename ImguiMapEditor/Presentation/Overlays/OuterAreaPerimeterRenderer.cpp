#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ICoordinateTransformer.h"
#include "Presentation/Overlays/GridSpanEdgeUtils.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace MapEditor::Presentation {

namespace {

constexpr int32_t kChunkSize = Config::Performance::CHUNK_SIZE;
constexpr uint64_t kInteriorMask = ((uint64_t{1} << kChunkSize) - 1u) << 1;
constexpr uint64_t kFullRowWithHalo = ((uint64_t{1} << (kChunkSize + 2)) - 1u);

[[nodiscard]] ImU32 scaleImColAlpha(ImU32 col, float factor) noexcept {
  if (factor >= 0.999f) return col;
  if (factor <= 0.0f) return 0u;
  const uint32_t a = static_cast<uint32_t>(std::clamp<long>(
      std::lround(static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFFu) * factor),
      0L, 255L));
  return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

[[nodiscard]] int8_t classifyCornerJoin(bool in_adj, bool out_adj) noexcept {
  if (!in_adj && !out_adj) return 1;  // Convex outer corner (+outset)
  if (in_adj && out_adj) return -1;   // Concave inner/hole corner (-outset)
  return 0;                           // Checkerboard touch or window clip
}

[[nodiscard]] uint64_t runBitMask(int start_bit, int run_len) noexcept {
  const uint64_t m =
      (run_len >= 64) ? ~uint64_t{0} : ((uint64_t{1} << run_len) - 1u);
  return m << start_bit;
}

template <typename IsAreaFn>
void emitTileCardinalEdges(int32_t x, int32_t y, int16_t z, IsAreaFn &&is_area,
                           std::vector<OutsetPerimeterSegment> &out) {
  for (const auto &d : kCardinalEdgeDirs) {
    if (!is_area(x + d[0], y + d[1], z)) {
      out.push_back({z, x + d[2], y + d[3], x + d[4], y + d[5],
                     static_cast<int8_t>(d[0]), static_cast<int8_t>(d[1]), 0, 0});
    }
  }
}

template <typename IsAreaFn>
void assignCornerJoins(std::vector<OutsetPerimeterSegment> &edges,
                       IsAreaFn &&is_area) {
  for (auto &s : edges) {
    if (s.ny != 0) {
      const int32_t in_y = (s.ny < 0) ? s.y0 : (s.y0 - 1);
      const int32_t out_y = (s.ny < 0) ? (s.y0 - 1) : s.y0;
      s.start_ext = classifyCornerJoin(is_area(s.x0 - 1, in_y, s.z),
                                       is_area(s.x0 - 1, out_y, s.z));
      s.end_ext = classifyCornerJoin(is_area(s.x1, in_y, s.z),
                                     is_area(s.x1, out_y, s.z));
    } else {
      const int32_t in_x = (s.nx < 0) ? s.x0 : (s.x0 - 1);
      const int32_t out_x = (s.nx < 0) ? (s.x0 - 1) : s.x0;
      s.start_ext = classifyCornerJoin(is_area(in_x, s.y0 - 1, s.z),
                                       is_area(out_x, s.y0 - 1, s.z));
      s.end_ext = classifyCornerJoin(is_area(in_x, s.y1, s.z),
                                     is_area(out_x, s.y1, s.z));
    }
  }
}

void emitBitRunsHorizontal(uint64_t bits, int16_t z, int32_t base_x,
                           int32_t edge_y, int8_t ny,
                           std::vector<OutsetPerimeterSegment> &out) {
  while (bits != 0u) {
    const int sb = std::countr_zero(bits);
    const int len = std::countr_one(bits >> sb);
    const int32_t x0 = base_x + (sb - 1);
    out.push_back({z, x0, edge_y, x0 + len, edge_y, 0, ny, 0, 0});
    bits &= ~runBitMask(sb, len);
  }
}

void emitBitRunsSpans(uint64_t bits, int16_t z, int32_t base_x, int32_t y,
                      std::vector<AreaTileSpan> &out) {
  while (bits != 0u) {
    const int sb = std::countr_zero(bits);
    const int len = std::countr_one(bits >> sb);
    const int32_t x0 = base_x + (sb - 1);
    appendMergedAreaSpan(out, z, y, x0, x0 + len - 1);
    bits &= ~runBitMask(sb, len);
  }
}

void emitBitVerticalEdges(uint64_t bits, int16_t z, int32_t base_x, int32_t y,
                          int32_t x_offset, int8_t nx,
                          std::vector<OutsetPerimeterSegment> &out) {
  while (bits != 0u) {
    const int bit = std::countr_zero(bits);
    const int32_t edge_x = base_x + (bit - 1) + x_offset;
    out.push_back({z, edge_x, y, edge_x, y + 1, nx, 0, 0, 0});
    bits &= (bits - 1u);
  }
}

template <typename IsAreaFn>
[[nodiscard]] uint64_t sampleChunkRowBits(int32_t base_x, int32_t wy, int16_t z,
                                          IsAreaFn &&is_area) noexcept {
  uint64_t bits = 0u;
  for (int32_t lx = 0; lx < kChunkSize; ++lx) {
    if (is_area(base_x + lx, wy, z)) {
      bits |= (uint64_t{1} << (lx + 1));
    }
  }
  return bits;
}

void buildFloorSmallSelection(SelectionPerimeterCache &cache,
                              const Rendering::ISelectionDataProvider &sel,
                              int16_t z) {
  auto &coords = cache.scratch_floor_coords;
  coords.clear();
  sel.forEachPositionOnFloor(z, [&](const Domain::Position &pos) {
    if (sel.isAreaTileSelected(pos)) coords.emplace_back(pos.y, pos.x);
  });
  if (coords.empty()) return;

  std::sort(coords.begin(), coords.end());
  coords.erase(std::unique(coords.begin(), coords.end()), coords.end());

  auto &floor_edges = cache.scratch_floor_segments;
  floor_edges.clear();
  const auto isArea = [&sel](int32_t x, int32_t y, int16_t fz) noexcept {
    return sel.isAreaTileSelected({x, y, fz});
  };
  for (const auto &[y, x] : coords) {
    appendMergedAreaSpan(cache.tile_spans, z, y, x, x);
    emitTileCardinalEdges(x, y, z, isArea, floor_edges);
  }
  mergeCollinearOutsetSegments(floor_edges);
  assignCornerJoins(floor_edges, isArea);
  cache.segments.insert(cache.segments.end(), floor_edges.begin(),
                        floor_edges.end());
}

void buildFloorWindowedChunks(SelectionPerimeterCache &cache,
                              const Rendering::ISelectionDataProvider &sel,
                              int16_t z, int32_t min_cx, int32_t min_cy,
                              int32_t max_cx, int32_t max_cy) {
  auto &floor_edges = cache.scratch_floor_segments;
  floor_edges.clear();
  const auto isArea = [&sel](int32_t x, int32_t y, int16_t fz) noexcept {
    return sel.isAreaTileSelected({x, y, fz});
  };

  for (int32_t cy = min_cy; cy <= max_cy; ++cy) {
    const int32_t base_y = cy * kChunkSize;
    for (int32_t cx = min_cx; cx <= max_cx; ++cx) {
      if (!sel.hasSelectionInChunk(cx, cy, z)) continue;
      const int32_t base_x = cx * kChunkSize;
      std::array<uint64_t, kChunkSize + 2> rows{};

      const bool has_n = sel.hasSelectionInChunk(cx, cy - 1, z);
      const bool has_s = sel.hasSelectionInChunk(cx, cy + 1, z);
      const bool has_w = sel.hasSelectionInChunk(cx - 1, cy, z);
      const bool has_e = sel.hasSelectionInChunk(cx + 1, cy, z);

      bool all_solid = has_n && has_s && has_w && has_e;
      for (int32_t ly = 0; ly < kChunkSize; ++ly) {
        const int32_t wy = base_y + ly;
        uint64_t rb = sampleChunkRowBits(base_x, wy, z, isArea);
        if (has_w && isArea(base_x - 1, wy, z)) rb |= uint64_t{1};
        if (has_e && isArea(base_x + kChunkSize, wy, z))
          rb |= (uint64_t{1} << (kChunkSize + 1));
        rows[static_cast<size_t>(ly + 1)] = rb;
        if (rb != kFullRowWithHalo) all_solid = false;
      }
      if (has_n) {
        rows[0] = sampleChunkRowBits(base_x, base_y - 1, z, isArea);
        if ((rows[0] & kInteriorMask) != kInteriorMask) all_solid = false;
      }
      if (has_s) {
        rows[kChunkSize + 1] =
            sampleChunkRowBits(base_x, base_y + kChunkSize, z, isArea);
        if ((rows[kChunkSize + 1] & kInteriorMask) != kInteriorMask)
          all_solid = false;
      }

      if (all_solid) {
        for (int32_t ly = 0; ly < kChunkSize; ++ly) {
          cache.tile_spans.push_back(
              {z, base_y + ly, base_x, base_x + kChunkSize - 1});
        }
        continue;
      }

      for (int32_t ly = 0; ly < kChunkSize; ++ly) {
        const size_t r = static_cast<size_t>(ly + 1);
        const uint64_t cur = rows[r] & kInteriorMask;
        if (cur == 0u) continue;
        const int32_t wy = base_y + ly;
        emitBitRunsSpans(cur, z, base_x, wy, cache.tile_spans);
        if (const uint64_t b = cur & ~rows[r - 1u])
          emitBitRunsHorizontal(b, z, base_x, wy, -1, floor_edges);
        if (const uint64_t b = cur & ~rows[r + 1u])
          emitBitRunsHorizontal(b, z, base_x, wy + 1, 1, floor_edges);
        if (const uint64_t b = cur & ~(rows[r] << 1))
          emitBitVerticalEdges(b, z, base_x, wy, 0, -1, floor_edges);
        if (const uint64_t b = cur & ~(rows[r] >> 1))
          emitBitVerticalEdges(b, z, base_x, wy, 1, 1, floor_edges);
      }
    }
  }

  mergeCollinearOutsetSegments(floor_edges);
  assignCornerJoins(floor_edges, isArea);
  cache.segments.insert(cache.segments.end(), floor_edges.begin(),
                        floor_edges.end());
}

struct ScreenSegment {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float length = 0.0f;
  bool horizontal = true;
};

[[nodiscard]] bool projectSegmentToScreen(
    const OutsetPerimeterSegment &seg,
    const Domain::ICoordinateTransformer &camera, float tile_px,
    float outset_px, float vp_min_x, float vp_min_y, float vp_max_x,
    float vp_max_y, float pad, ScreenSegment &out) noexcept {
  const glm::vec2 base = camera.tileToScreen({seg.x0, seg.y0, seg.z});
  const bool horiz = (seg.ny != 0);
  const float span_px =
      static_cast<float>(horiz ? (seg.x1 - seg.x0) : (seg.y1 - seg.y0)) * tile_px;
  if (horiz) {
    const float y = base.y + static_cast<float>(seg.ny) * outset_px;
    const float x0 = base.x - static_cast<float>(seg.start_ext) * outset_px;
    const float x1 = base.x + span_px + static_cast<float>(seg.end_ext) * outset_px;
    if (y < vp_min_y - pad || y > vp_max_y + pad || x1 <= x0 + 0.5f ||
        x1 < vp_min_x - pad || x0 > vp_max_x + pad)
      return false;
    out = {x0, y, x1 - x0, true};
    return true;
  }
  const float x = base.x + static_cast<float>(seg.nx) * outset_px;
  const float y0 = base.y - static_cast<float>(seg.start_ext) * outset_px;
  const float y1 = base.y + span_px + static_cast<float>(seg.end_ext) * outset_px;
  if (x < vp_min_x - pad || x > vp_max_x + pad || y1 <= y0 + 0.5f ||
      y1 < vp_min_y - pad || y0 > vp_max_y + pad)
    return false;
  out = {x, y0, y1 - y0, false};
  return true;
}

void drawAxisAlignedStroke(ImDrawList *dl, const ScreenSegment &s, ImU32 col,
                           float thickness, float vp_min_x, float vp_min_y,
                           float vp_max_x, float vp_max_y, float clip_pad) {
  const float vis_min = s.horizontal ? (vp_min_x - clip_pad - s.x0)
                                     : (vp_min_y - clip_pad - s.y0);
  const float vis_max = s.horizontal ? (vp_max_x + clip_pad - s.x0)
                                     : (vp_max_y + clip_pad - s.y0);
  const float t0 = std::clamp(vis_min, 0.0f, s.length);
  const float t1 = std::clamp(vis_max, 0.0f, s.length);
  if (t1 <= t0 + 0.25f) return;

  if (s.horizontal) {
    dl->AddLine(ImVec2(s.x0 + t0, s.y0), ImVec2(s.x0 + t1, s.y0), col, thickness);
  } else {
    dl->AddLine(ImVec2(s.x0, s.y0 + t0), ImVec2(s.x0, s.y0 + t1), col, thickness);
  }
}

void drawFloorStrokePass(ImDrawList *dl,
                         const Domain::ICoordinateTransformer &camera,
                         std::span<const OutsetPerimeterSegment> floor_segs,
                         ImU32 col, float thickness, float tile_px,
                         float eff_outset, float vp_min_x, float vp_min_y,
                         float vp_max_x, float vp_max_y, float cull_pad) {
  if (col == 0u || ((col >> IM_COL32_A_SHIFT) & 0xFFu) == 0u ||
      !(thickness > 0.0f)) {
    return;
  }
  for (const auto &seg : floor_segs) {
    ScreenSegment sc{};
    if (projectSegmentToScreen(seg, camera, tile_px, eff_outset, vp_min_x,
                               vp_min_y, vp_max_x, vp_max_y, cull_pad, sc)) {
      drawAxisAlignedStroke(dl, sc, col, thickness, vp_min_x, vp_min_y,
                            vp_max_x, vp_max_y, cull_pad);
    }
  }
}

} // namespace

void updateSelectionPerimeterCache(
    SelectionPerimeterCache &cache,
    const Rendering::ISelectionDataProvider &sel, int16_t active_floor,
    bool show_all_floors, Core::FloorVisibilityMode vis_mode,
    const Domain::ICoordinateTransformer &camera) {
  if (!sel.hasSelection()) {
    cache.clear();
    return;
  }

  const uint64_t rev = sel.getSelectionRevision();
  const size_t unique_tiles = sel.getUniqueTileCount();
  const bool want_windowed =
      unique_tiles > SelectionPerimeterCache::kSmallSelectionTileThreshold;
  const Rendering::FloorRange range =
      Rendering::FloorIterator::calculateRangeWithToggle(
          active_floor, show_all_floors, vis_mode);
  const Domain::Position min_b = sel.getMinBound();
  const Domain::Position max_b = sel.getMaxBound();

  int32_t req_min_cx = 0, req_min_cy = 0, req_max_cx = -1, req_max_cy = -1;
  if (want_windowed) {
    const glm::vec2 vp_pos = camera.getViewportPos();
    const Domain::Position tl = camera.screenToTile(vp_pos);
    const Domain::Position br =
        camera.screenToTile(vp_pos + camera.getViewportSize());
    const float cur_off =
        Rendering::FloorIterator::getFloorOffset(active_floor, active_floor);
    const int32_t shift_a = static_cast<int32_t>(std::lround(
        (Rendering::FloorIterator::getFloorOffset(active_floor, range.start_z) -
         cur_off) /
        Config::Rendering::TILE_SIZE));
    const int32_t shift_b = static_cast<int32_t>(std::lround(
        (Rendering::FloorIterator::getFloorOffset(active_floor, range.end_z) -
         cur_off) /
        Config::Rendering::TILE_SIZE));
    const int32_t min_shift = std::min({0, shift_a, shift_b});
    const int32_t max_shift = std::max({0, shift_a, shift_b});

    const int32_t vx0 = std::max(min_b.x, std::min(tl.x, br.x) + min_shift - 2);
    const int32_t vy0 = std::max(min_b.y, std::min(tl.y, br.y) + min_shift - 2);
    const int32_t vx1 = std::min(max_b.x, std::max(tl.x, br.x) + max_shift + 2);
    const int32_t vy1 = std::min(max_b.y, std::max(tl.y, br.y) + max_shift + 2);
    if (vx0 <= vx1 && vy0 <= vy1) {
      req_min_cx = Domain::floorDivChunk(vx0);
      req_min_cy = Domain::floorDivChunk(vy0);
      req_max_cx = Domain::floorDivChunk(vx1);
      req_max_cy = Domain::floorDivChunk(vy1);
    }
  }

  const bool base_match =
      cache.valid && rev != 0u && cache.selection_revision == rev &&
      cache.unique_tile_count == unique_tiles &&
      cache.is_windowed == want_windowed &&
      cache.active_floor == active_floor &&
      cache.show_all_floors == show_all_floors && cache.vis_mode == vis_mode;
  if (base_match) {
    if (!want_windowed) return;
    const bool inside =
        (req_min_cx > req_max_cx && cache.cached_min_cx > cache.cached_max_cx) ||
        (req_min_cx >= cache.cached_min_cx &&
         req_min_cy >= cache.cached_min_cy &&
         req_max_cx <= cache.cached_max_cx &&
         req_max_cy <= cache.cached_max_cy);
    if (inside) return;
  }

  cache.segments.clear();
  cache.tile_spans.clear();
  cache.valid = true;
  cache.is_windowed = want_windowed;
  cache.selection_revision = rev;
  cache.unique_tile_count = unique_tiles;
  cache.active_floor = active_floor;
  cache.show_all_floors = show_all_floors;
  cache.vis_mode = vis_mode;

  int32_t bmin_cx = req_min_cx, bmin_cy = req_min_cy;
  int32_t bmax_cx = req_max_cx, bmax_cy = req_max_cy;
  if (want_windowed && req_min_cx <= req_max_cx && req_min_cy <= req_max_cy) {
    constexpr int32_t pad = SelectionPerimeterCache::kHugeWindowHysteresisChunks;
    bmin_cx = std::max(Domain::floorDivChunk(min_b.x), req_min_cx - pad);
    bmin_cy = std::max(Domain::floorDivChunk(min_b.y), req_min_cy - pad);
    bmax_cx = std::min(Domain::floorDivChunk(max_b.x), req_max_cx + pad);
    bmax_cy = std::min(Domain::floorDivChunk(max_b.y), req_max_cy + pad);
  }
  cache.cached_min_cx = bmin_cx;
  cache.cached_min_cy = bmin_cy;
  cache.cached_max_cx = bmax_cx;
  cache.cached_max_cy = bmax_cy;

  for (int z = range.start_z; z >= range.end_z; --z) {
    if (z < min_b.z || z > max_b.z) continue;
    const int16_t fz = static_cast<int16_t>(z);
    if (!want_windowed) {
      buildFloorSmallSelection(cache, sel, fz);
    } else if (bmin_cx <= bmax_cx && bmin_cy <= bmax_cy) {
      buildFloorWindowedChunks(cache, sel, fz, bmin_cx, bmin_cy, bmax_cx, bmax_cy);
    }
  }
  if (want_windowed && !cache.tile_spans.empty()) {
    mergeAreaTileSpans(cache.tile_spans);
  }
}

void extractTileSetOutsetPerimeter(
    std::span<const Domain::Position> tiles,
    std::vector<OutsetPerimeterSegment> &out,
    std::vector<Domain::Position> &scratch_sorted,
    std::vector<OutsetPerimeterSegment> *scratch_floor_edges) {
  out.clear();
  if (tiles.empty()) return;

  scratch_sorted.assign(tiles.begin(), tiles.end());
  auto posLess = [](const Domain::Position &a,
                    const Domain::Position &b) noexcept {
    if (a.z != b.z) return a.z > b.z;
    if (a.y != b.y) return a.y < b.y;
    return a.x < b.x;
  };
  std::sort(scratch_sorted.begin(), scratch_sorted.end(), posLess);
  scratch_sorted.erase(
      std::unique(scratch_sorted.begin(), scratch_sorted.end()),
      scratch_sorted.end());

  std::vector<OutsetPerimeterSegment> local_floor_edges;
  auto &floor_edges =
      scratch_floor_edges ? *scratch_floor_edges : local_floor_edges;
  for (size_t idx = 0u; idx < scratch_sorted.size();) {
    const int16_t z = scratch_sorted[idx].z;
    size_t end = idx + 1u;
    while (end < scratch_sorted.size() && scratch_sorted[end].z == z) ++end;
    const auto fb = scratch_sorted.begin() + static_cast<ptrdiff_t>(idx);
    const auto fe = scratch_sorted.begin() + static_cast<ptrdiff_t>(end);
    auto hasTile = [&](int32_t x, int32_t y, int16_t fz) noexcept {
      return std::binary_search(fb, fe, Domain::Position{x, y, fz}, posLess);
    };

    floor_edges.clear();
    for (size_t i = idx; i < end; ++i) {
      emitTileCardinalEdges(scratch_sorted[i].x, scratch_sorted[i].y, z, hasTile,
                            floor_edges);
    }
    mergeCollinearOutsetSegments(floor_edges);
    assignCornerJoins(floor_edges, hasTile);
    out.insert(out.end(), floor_edges.begin(), floor_edges.end());
    idx = end;
  }
}

void extractTileSetOutsetPerimeter(std::span<const Domain::Position> tiles,
                                   std::vector<OutsetPerimeterSegment> &out) {
  std::vector<Domain::Position> scratch_sorted;
  extractTileSetOutsetPerimeter(tiles, out, scratch_sorted);
}

void drawOutsetPerimeterSegments(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    std::span<const OutsetPerimeterSegment> segments, int16_t active_floor,
    const OuterPerimeterDrawStyle &style) {
  if (!draw_list || segments.empty()) return;
  const float zoom = camera.getZoom();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  if (!(zoom > 0.0f) || !(tile_px > 0.0f)) return;

  float eff_outset = 0.0f;
  if (style.outset_px > 0.0f && tile_px >= 12.0f) {
    const float desired =
        (zoom < 0.5f) ? std::min(style.outset_px, 1.0f) : style.outset_px;
    eff_outset = std::min(desired, tile_px * 0.25f);
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_min_x = vp_pos.x, vp_min_y = vp_pos.y;
  const float vp_max_x = vp_pos.x + vp_size.x, vp_max_y = vp_pos.y + vp_size.y;
  const float cull_pad = style.halo_width_px + eff_outset + 4.0f;

  for (size_t idx = 0u; idx < segments.size();) {
    const int16_t floor_z = segments[idx].z;
    size_t end = idx + 1u;
    while (end < segments.size() && segments[end].z == floor_z) ++end;
    const auto floor_span = segments.subspan(idx, end - idx);
    const float a_scale =
        (floor_z == active_floor) ? 1.0f : style.non_active_floor_alpha;

    drawFloorStrokePass(draw_list, camera, floor_span,
                        scaleImColAlpha(style.halo_color, a_scale),
                        style.halo_width_px, tile_px, eff_outset, vp_min_x,
                        vp_min_y, vp_max_x, vp_max_y, cull_pad);
    drawFloorStrokePass(draw_list, camera, floor_span,
                        scaleImColAlpha(style.core_color, a_scale),
                        style.core_width_px, tile_px, eff_outset, vp_min_x,
                        vp_min_y, vp_max_x, vp_max_y, cull_pad);
    idx = end;
  }
}

void drawAreaTileSpans(ImDrawList *draw_list,
                       const Domain::ICoordinateTransformer &camera,
                       std::span<const AreaTileSpan> spans,
                       int16_t active_floor, ImU32 wash_color,
                       float non_active_floor_alpha) {
  if (!draw_list || spans.empty() || wash_color == 0u ||
      ((wash_color >> IM_COL32_A_SHIFT) & 0xFFu) == 0u) {
    return;
  }
  const float zoom = camera.getZoom();
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  if (!(zoom > 0.0f) || !(tile_px > 0.0f)) return;

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const float vp_min_x = vp_pos.x, vp_min_y = vp_pos.y;
  const float vp_max_x = vp_pos.x + vp_size.x, vp_max_y = vp_pos.y + vp_size.y;

  for (const auto &span : spans) {
    const glm::vec2 tl = camera.tileToScreen({span.x0, span.y, span.z});
    const float x1 = tl.x + static_cast<float>(span.x1 - span.x0 + 1) * tile_px;
    const float y1 = tl.y + tile_px;
    if (x1 < vp_min_x || tl.x > vp_max_x || y1 < vp_min_y || tl.y > vp_max_y)
      continue;
    const ImU32 col = (span.z == active_floor)
                          ? wash_color
                          : scaleImColAlpha(wash_color, non_active_floor_alpha);
    if (((col >> IM_COL32_A_SHIFT) & 0xFFu) == 0u) continue;
    draw_list->AddRectFilled(
        ImVec2(std::max(tl.x, vp_min_x), std::max(tl.y, vp_min_y)),
        ImVec2(std::min(x1, vp_max_x), std::min(y1, vp_max_y)), col, 0.0f);
  }
}

} // namespace MapEditor::Presentation
