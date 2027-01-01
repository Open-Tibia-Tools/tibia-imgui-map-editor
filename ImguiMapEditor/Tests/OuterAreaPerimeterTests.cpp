#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Presentation;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

struct TestCamera final : Domain::ICoordinateTransformer {
  glm::vec2 cam_pos{0.0f, 0.0f};
  glm::vec2 vp_pos{0.0f, 0.0f};
  glm::vec2 vp_size{1200.0f, 900.0f};
  float zoom = 1.0f;
  int current_floor = 7;

  Domain::Position screenToTile(const glm::vec2 &s) const override {
    const float ts = Config::Rendering::TILE_SIZE * zoom;
    const glm::vec2 rel = (s - vp_pos) / ts + cam_pos;
    return {static_cast<int32_t>(std::floor(rel.x)),
            static_cast<int32_t>(std::floor(rel.y)),
            static_cast<int16_t>(current_floor)};
  }

  glm::vec2 tileToScreen(const Domain::Position &p) const override {
    const float ts = Config::Rendering::TILE_SIZE * zoom;
    const float z_off = static_cast<float>(current_floor - p.z) * ts;
    return {vp_pos.x + (static_cast<float>(p.x) - cam_pos.x) * ts + z_off,
            vp_pos.y + (static_cast<float>(p.y) - cam_pos.y) * ts + z_off};
  }

  glm::vec2 getCameraPosition() const override { return cam_pos; }
  float getZoom() const override { return zoom; }
  int getCurrentFloor() const override { return current_floor; }
  glm::vec2 getViewportPos() const override { return vp_pos; }
  glm::vec2 getViewportSize() const override { return vp_size; }
};

[[nodiscard]] uint64_t packTileKey(const Domain::Position &p) noexcept {
  const uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(p.x));
  const uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(p.y));
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint16_t>(p.z));
  return (uz << 48) | ((uy & 0xFFFFFFULL) << 24) | (ux & 0xFFFFFFULL);
}

struct MockAreaProvider final : Rendering::ISelectionDataProvider {
  std::vector<Domain::Position> area_tiles;
  std::unordered_set<uint64_t> area_set;
  std::unordered_set<uint64_t> chunk_set;
  Domain::Position min_b{0, 0, 7};
  Domain::Position max_b{0, 0, 7};
  uint64_t revision = 1u;
  size_t fake_unique_tile_count = 0u; // > 0 forces windowed path for parity test

  void setTiles(const std::vector<Domain::Position> &tiles, uint64_t rev,
                size_t override_unique_count = 0u) {
    area_tiles = tiles;
    area_set.clear();
    chunk_set.clear();
    revision = rev;
    fake_unique_tile_count = override_unique_count;
    if (tiles.empty()) {
      return;
    }
    min_b = max_b = tiles.front();
    for (const auto &p : tiles) {
      area_set.insert(packTileKey(p));
      const int32_t cx = (p.x >= 0) ? (p.x / 32) : ((p.x - 31) / 32);
      const int32_t cy = (p.y >= 0) ? (p.y / 32) : ((p.y - 31) / 32);
      chunk_set.insert(packTileKey({cx, cy, p.z}));
      min_b.x = std::min(min_b.x, p.x);
      min_b.y = std::min(min_b.y, p.y);
      min_b.z = std::min(min_b.z, p.z);
      max_b.x = std::max(max_b.x, p.x);
      max_b.y = std::max(max_b.y, p.y);
      max_b.z = std::max(max_b.z, p.z);
    }
  }

  bool hasSelection() const override { return !area_tiles.empty(); }
  uint64_t getSelectionRevision() const noexcept override { return revision; }
  size_t getSelectionCount() const override { return getUniqueTileCount(); }
  size_t getUniqueTileCount() const override {
    return fake_unique_tile_count > 0u ? fake_unique_tile_count
                                       : area_tiles.size();
  }
  bool hasSelectionAt(const Domain::Position &p) const override {
    return area_set.contains(packTileKey(p));
  }
  bool isGroundSelected(const Domain::Position &p) const override {
    return hasSelectionAt(p);
  }
  bool isItemSelected(const Domain::Position &, uint32_t) const override {
    return false;
  }
  bool isCreatureSelected(const Domain::Position &) const override {
    return false;
  }
  bool isSpawnSelected(const Domain::Position &) const override { return false; }
  bool isAreaTileSelected(const Domain::Position &p) const noexcept override {
    return area_set.contains(packTileKey(p));
  }
  bool hasSelectionInChunk(int32_t cx, int32_t cy, int32_t z) const override {
    return chunk_set.contains(packTileKey({cx, cy, static_cast<int16_t>(z)}));
  }
  Domain::Position getMinBound() const override { return min_b; }
  Domain::Position getMaxBound() const override { return max_b; }
  void forEachEntryOnFloor(int16_t floor,
                           const EntryCallback &cb) const override {
    if (!cb) return;
    for (const auto &p : area_tiles) {
      if (p.z == floor) cb(p, Domain::Selection::EntityType::Ground);
    }
  }
  void forEachPositionOnFloor(int16_t floor,
                              const PositionCallback &cb) const override {
    if (!cb) return;
    for (const auto &p : area_tiles) {
      if (p.z == floor) cb(p);
    }
  }
};

const OutsetPerimeterSegment *
findSeg(const std::vector<OutsetPerimeterSegment> &segs, int16_t z, int32_t x0,
        int32_t y0, int32_t x1, int32_t y1, int8_t nx, int8_t ny) {
  for (const auto &s : segs) {
    if (s.z == z && s.x0 == x0 && s.y0 == y0 && s.x1 == x1 && s.y1 == y1 &&
        s.nx == nx && s.ny == ny) {
      return &s;
    }
  }
  return nullptr;
}

void testCornerJoinsConvexConcaveHoleAndCheckerboard() {
  // 1. Single 1x1 tile -> 4 segments, all +1 convex corners
  std::vector<OutsetPerimeterSegment> segs;
  extractTileSetOutsetPerimeter(std::vector<Domain::Position>{{5, 5, 7}}, segs);
  require(segs.size() == 4u, "1x1 tile must produce 4 outer segments");
  for (const auto &s : segs) {
    require(s.start_ext == 1 && s.end_ext == 1,
            "1x1 outer segments must all have convex +1 joins");
  }

  // 2. L-shape {(5,5), (5,6), (6,6)} -> concave inner corner at (6,6)
  extractTileSetOutsetPerimeter(
      std::vector<Domain::Position>{{5, 5, 7}, {5, 6, 7}, {6, 6, 7}}, segs);
  require(segs.size() == 6u, "L-shape must merge into 6 segments");
  const auto *right_top = findSeg(segs, 7, 6, 5, 6, 6, 1, 0);
  const auto *top_right = findSeg(segs, 7, 6, 6, 7, 6, 0, -1);
  require(right_top != nullptr && top_right != nullptr,
          "L-shape concave edges must exist");
  require(right_top->start_ext == 1 && right_top->end_ext == -1,
          "L-shape vertical concave edge must trim end (-1)");
  require(top_right->start_ext == -1 && top_right->end_ext == 1,
          "L-shape horizontal concave edge must trim start (-1)");

  // 3. 3x3 ring with 1x1 inner void hole at (6,6)
  std::vector<Domain::Position> ring;
  for (int32_t y = 5; y <= 7; ++y) {
    for (int32_t x = 5; x <= 7; ++x) {
      if (x == 6 && y == 6) continue;
      ring.push_back({x, y, 7});
    }
  }
  extractTileSetOutsetPerimeter(ring, segs);
  require(segs.size() == 8u, "3x3 ring with 1x1 hole must merge to 8 segments");
  const auto *hole_top = findSeg(segs, 7, 6, 6, 7, 6, 0, 1);
  const auto *hole_bot = findSeg(segs, 7, 6, 7, 7, 7, 0, -1);
  const auto *hole_left = findSeg(segs, 7, 6, 6, 6, 7, 1, 0);
  const auto *hole_right = findSeg(segs, 7, 7, 6, 7, 7, -1, 0);
  require(hole_top && hole_bot && hole_left && hole_right,
          "All 4 inner hole edges must be emitted with inward-facing normals");
  for (const auto *hs : {hole_top, hole_bot, hole_left, hole_right}) {
    require(hs->start_ext == -1 && hs->end_ext == -1,
            "Inner 1x1 void hole edges must trim both ends (-1)");
  }

  // 4. Checkerboard {(5,5), (6,6)} -> diagonal touch vertex (6,6) must be 0
  extractTileSetOutsetPerimeter(
      std::vector<Domain::Position>{{5, 5, 7}, {6, 6, 7}}, segs);
  require(segs.size() == 8u, "Checkerboard of 2 tiles must produce 8 segments");
  const auto *a_bot = findSeg(segs, 7, 5, 6, 6, 6, 0, 1);
  const auto *a_right = findSeg(segs, 7, 6, 5, 6, 6, 1, 0);
  const auto *b_top = findSeg(segs, 7, 6, 6, 7, 6, 0, -1);
  const auto *b_left = findSeg(segs, 7, 6, 6, 6, 7, -1, 0);
  require(a_bot && a_right && b_top && b_left,
          "Checkerboard touching segments must exist");
  require(a_bot->start_ext == 1 && a_bot->end_ext == 0,
          "Checkerboard tile A bottom edge must stop at 0 at shared vertex");
  require(a_right->start_ext == 1 && a_right->end_ext == 0,
          "Checkerboard tile A right edge must stop at 0 at shared vertex");
  require(b_top->start_ext == 0 && b_top->end_ext == 1,
          "Checkerboard tile B top edge must stop at 0 at shared vertex");
  require(b_left->start_ext == 0 && b_left->end_ext == 1,
          "Checkerboard tile B left edge must stop at 0 at shared vertex");

  // 5. Zero-alloc scratch_floor_edges overload matches 2-arg overload
  std::vector<Domain::Position> scratch_sorted;
  std::vector<OutsetPerimeterSegment> scratch_edges;
  scratch_edges.reserve(64);
  const size_t cap_before = scratch_edges.capacity();
  std::vector<OutsetPerimeterSegment> segs_reuse;
  extractTileSetOutsetPerimeter(ring, segs_reuse, scratch_sorted, &scratch_edges);
  require(segs_reuse.size() == 8u && scratch_edges.capacity() == cap_before,
          "Reusable scratch_floor_edges must preserve capacity and output parity");
}

void testWindowedChunkParityVsUnwindowed() {
  // Region [10..85] x [10..85] spans chunks (0..2, 0..2), making chunk (1,1)
  // [32..63]x[32..63] completely interior (exercises the all_solid O(1) fast path!),
  // plus a 2x2 void hole straddling chunk boundary (31..32, 40..41).
  std::vector<Domain::Position> tiles;
  tiles.reserve(76u * 76u);
  for (int32_t y = 10; y <= 85; ++y) {
    for (int32_t x = 10; x <= 85; ++x) {
      if ((x == 31 || x == 32) && (y == 40 || y == 41)) continue;
      tiles.push_back({x, y, 7});
    }
  }

  TestCamera cam;
  cam.cam_pos = {0.0f, 0.0f};
  cam.vp_size = {3200.0f, 3200.0f}; // Covers tiles [0..100] x [0..100]
  cam.zoom = 1.0f;
  cam.current_floor = 7;

  MockAreaProvider small_prov;
  small_prov.setTiles(tiles, 1u, 0u); // Unwindowed small path
  SelectionPerimeterCache small_cache;
  updateSelectionPerimeterCache(small_cache, small_prov, 7, false,
                                Core::FloorVisibilityMode::ClientVisible, cam);
  require(!small_cache.is_windowed, "Small selection must use unwindowed path");

  MockAreaProvider huge_prov;
  huge_prov.setTiles(tiles, 1u, 20000u); // Forces windowed chunk-bitset path
  SelectionPerimeterCache huge_cache;
  updateSelectionPerimeterCache(huge_cache, huge_prov, 7, false,
                                Core::FloorVisibilityMode::ClientVisible, cam);
  require(huge_cache.is_windowed, "Huge selection must use windowed chunk path");

  require(small_cache.segments.size() == 8u &&
              huge_cache.segments.size() == small_cache.segments.size(),
          "Windowed chunk-bitset path must match unwindowed merged segment count (8)");
  for (size_t i = 0; i < small_cache.segments.size(); ++i) {
    const auto &a = small_cache.segments[i];
    const auto &b = huge_cache.segments[i];
    require(a.z == b.z && a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 &&
                a.y1 == b.y1 && a.nx == b.nx && a.ny == b.ny &&
                a.start_ext == b.start_ext && a.end_ext == b.end_ext,
            "Windowed segment geometry & corner joins must match unwindowed 1:1");
  }

  // Verify tile spans cover exact tile count in both paths
  auto countSpanTiles = [](const std::vector<AreaTileSpan> &spans) {
    size_t total = 0u;
    for (const auto &sp : spans) {
      total += static_cast<size_t>(sp.x1 - sp.x0 + 1);
    }
    return total;
  };
  require(countSpanTiles(small_cache.tile_spans) == tiles.size() &&
              countSpanTiles(huge_cache.tile_spans) == tiles.size(),
          "Windowed tile spans must cover exact area tile count with zero duplicates");
}

std::pair<float, float>
measureHorizontalStrokeSpan(const ImDrawList *dl, int start_vtx) {
  float min_x = 1e9f;
  float max_x = -1e9f;
  for (int i = start_vtx; i < dl->VtxBuffer.Size; ++i) {
    min_x = std::min(min_x, dl->VtxBuffer[i].pos.x);
    max_x = std::max(max_x, dl->VtxBuffer[i].pos.x);
  }
  return {min_x, max_x};
}

void testSolidOutsetPerimeterAndMultiFloorSpanDraw() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(2048.0f, 1024.0f));
  TestCamera cam;
  cam.cam_pos = {0.0f, 0.0f};
  cam.vp_size = {2048.0f, 1024.0f};
  cam.zoom = 1.0f;
  cam.current_floor = 7;

  OuterPerimeterDrawStyle style{};
  style.core_color = IM_COL32(255, 196, 68, 230);
  style.halo_color = IM_COL32(10, 12, 16, 200);
  style.core_width_px = 1.5f;
  style.halo_width_px = 3.0f;
  style.outset_px = 2.0f;

  // Segment A: full horizontal edge from x=10 to x=60 (convex +1 start & end)
  const OutsetPerimeterSegment seg_full{7, 10, 5, 60, 5, 0, -1, 1, 1};
  // Segment B: exact same boundary clipped at chunk boundary x=32 to x=60
  const OutsetPerimeterSegment seg_clipped{7, 32, 5, 60, 5, 0, -1, 0, 1};

  ImGui::NewFrame();
  ImGui::Begin("SolidFull");
  ImDrawList *dl_full = ImGui::GetWindowDrawList();
  const int v0 = dl_full->VtxBuffer.Size;
  drawOutsetPerimeterSegments(dl_full, cam, std::span{&seg_full, 1}, 7, style);
  require(dl_full->VtxBuffer.Size > v0,
          "drawOutsetPerimeterSegments must emit solid halo+core vertices");
  const auto [full_min_x, full_max_x] =
      measureHorizontalStrokeSpan(dl_full, v0);
  ImGui::End();
  ImGui::Render();

  ImGui::NewFrame();
  ImGui::Begin("SolidClipped");
  ImDrawList *dl_clip = ImGui::GetWindowDrawList();
  const int vc0 = dl_clip->VtxBuffer.Size;
  drawOutsetPerimeterSegments(dl_clip, cam, std::span{&seg_clipped, 1}, 7,
                              style);
  require(dl_clip->VtxBuffer.Size > vc0,
          "Clipped solid segment must emit halo+core vertices");
  const auto [clip_min_x, clip_max_x] =
      measureHorizontalStrokeSpan(dl_clip, vc0);
  const std::vector<AreaTileSpan> spans{{8, 5, 10, 14}, {7, 5, 10, 14}};
  const int v_span0 = dl_clip->VtxBuffer.Size;
  drawAreaTileSpans(dl_clip, cam, spans, 7, IM_COL32(255, 196, 68, 40), 0.55f);
  require(dl_clip->VtxBuffer.Size > v_span0,
          "drawAreaTileSpans must emit fill vertices across floors");
  ImGui::End();
  ImGui::Render();

  require(std::fabs(full_max_x - clip_max_x) < 1.0f &&
              clip_min_x > full_min_x,
          "Solid outset stroke must align cleanly across clipped chunk bounds");
}

} // namespace

TME_TEST_MAIN(OuterAreaPerimeterTests) {
  try {
    testCornerJoinsConvexConcaveHoleAndCheckerboard();
    testWindowedChunkParityVsUnwindowed();
    testSolidOutsetPerimeterAndMultiFloorSpanDraw();
    std::cout << "OuterAreaPerimeterTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "OuterAreaPerimeterTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
