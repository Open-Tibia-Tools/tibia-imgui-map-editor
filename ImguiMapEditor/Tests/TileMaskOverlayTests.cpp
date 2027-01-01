#include "Tests/OverlayGlTestHelpers.h"

#include "Core/Config.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Rendering/Overlays/TileMaskGpuBuffer.h"
#include "Rendering/Overlays/TileMaskOverlayRenderer.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using OverlayGlTests::GpuHarness;
using OverlayGlTests::OffscreenTarget;
using OverlayGlTests::sampleTopDownRgba;

void require(bool cond, std::string_view msg) {
  OverlayGlTests::requireCheck(cond, msg);
}

Rendering::TileMaskDrawParams makeParams(
    const Rendering::TileMaskFloorSlice &slice, int w, int h, float zoom,
    const glm::vec2 &world_origin_screen_px,
    const glm::ivec2 &mask_origin_tile = {0, 0},
    const glm::ivec4 &map_bounds = {0, 0, 0, 0}, bool classic_mode = false,
    float outset_px = 0.0f) {
  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const glm::vec2 ref_screen =
      world_origin_screen_px +
      glm::vec2(static_cast<float>(slice.page_min_cx * Domain::Chunk::SIZE +
                                   mask_origin_tile.x),
                static_cast<float>(slice.page_min_cy * Domain::Chunk::SIZE +
                                   mask_origin_tile.y)) *
          tile_px;

  Rendering::TileMaskDrawParams dp{};
  dp.quad_screen_px = {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)};
  dp.display_pos_px = {0.0f, 0.0f};
  dp.display_size_px = {static_cast<float>(w), static_cast<float>(h)};
  dp.fb_scale = {1.0f, 1.0f};
  dp.fb_size_px = {w, h};
  dp.scissor_screen_px = {0, 0, w, h};
  dp.ref_tile_screen_px = ref_screen;
  dp.page_min_chunk = {slice.page_min_cx, slice.page_min_cy};
  dp.page_grid_size = {slice.page_grid_w, slice.page_grid_h};
  dp.mask_origin_tile = mask_origin_tile;
  dp.map_bounds_tiles = map_bounds;
  dp.page_table_offset = slice.page_table_offset;
  dp.zoom = zoom;
  dp.wash_color = {0.15f, 0.70f, 1.0f, 0.25f};
  dp.hatch_color = classic_mode ? glm::vec4{0.0f}
                                : glm::vec4{0.20f, 0.90f, 1.0f, 0.35f};
  dp.hatch_period_world_px = 8.0f;
  dp.hatch_width_px = 1.0f;
  dp.halo_color = classic_mode ? glm::vec4{0.0f}
                               : glm::vec4{0.0f, 0.0f, 0.0f, 0.85f};
  dp.core_color = {1.0f, 0.85f, 0.15f, 1.0f};
  dp.halo_width_px = classic_mode ? 0.0f : 3.2f;
  dp.core_width_px = 1.6f;
  dp.outset_px = outset_px;
  dp.max_search_radius = 8;
  return dp;
}

void drawMask(GpuHarness &gpu, OffscreenTarget &target,
              const Rendering::TileMaskOverlayRenderer &renderer,
              Rendering::TileMaskGpuBuffer &gpu_buf,
              const Domain::ChunkTileMask &mask, int w, int h, float zoom,
              const glm::vec2 &world_origin_screen_px,
              const glm::ivec2 &mask_origin_tile = {0, 0},
              const glm::ivec4 &map_bounds = {0, 0, 0, 0},
              bool classic_mode = false, float outset_px = 0.0f,
              bool via_imgui_callback = false) {
  target.clear(gpu.ctx, 0.0f, 0.0f, 0.0f, 0.0f);
  gpu.runSingleFrame(target.target, [&](Rendering::GpuFrameContext &frame,
                                        SDL_GPUCommandBuffer *cmd) {
    (void)gpu_buf.sync(frame, mask);
    require(gpu_buf.hasActiveFloors(), "TileMaskGpuBuffer::sync failed");
    require(frame.flushPendingOverlayUploads(),
            "flushPendingOverlayUploads failed");
    gpu.staging.unmapAll();

    const auto slice = gpu_buf.floors()[0];
    const auto params = makeParams(slice, w, h, zoom, world_origin_screen_px,
                                   mask_origin_tile, map_bounds, classic_mode,
                                   outset_px);
    const SDL_GPUColorTargetInfo ct = target.target.makeLoadColorTargetInfo();
    SDL_GPURenderPass *rp = frame.beginSwapchainRenderPass(ct, nullptr);
    require(rp != nullptr, "beginSwapchainRenderPass failed");
    if (via_imgui_callback) {
      renderer.recordImGuiCallback(frame, gpu_buf, params);
    } else {
      renderer.draw(cmd, rp, target.target.format(), gpu_buf, params);
    }
    frame.endSwapchainRenderPass();
  });
}

// 1. Chunk-seam halo continuity across x=31|32 at 2%, 25%, and 100% zoom.
void testChunkSeamContinuityAcrossZooms(GpuHarness &gpu,
                                        Rendering::TileMaskOverlayRenderer &renderer) {
  Domain::ChunkTileMask mask;
  // 64x63 block spanning 2 ALL_SOLID chunks (0,0),(1,0) and 2 partial pooled
  // chunks (0,1),(1,1): tests ALL_SOLID|ALL_SOLID, ALL_SOLID|POOLED, and
  // POOLED|POOLED seams across x=31|32 and y=31|32.
  for (int32_t y = 0; y < 63; ++y) {
    mask.stampRowSpan(y, 0, 63, 7);
  }

  Rendering::TileMaskGpuBuffer gpu_buf;

  struct ZoomCase {
    const char *label;
    float zoom;
    int target_w;
    int target_h;
    glm::vec2 origin_px;
  };
  const std::array<ZoomCase, 3> cases = {{
      {"2%", 0.02f, 128, 128, {32.0f, 32.0f}},
      {"25%", 0.25f, 640, 640, {64.0f, 64.0f}},
      {"100%", 1.0f, 256, 256, {-32.0f * 28.0f, 32.0f}},
  }};

  for (const auto &c : cases) {
    OffscreenTarget target(gpu.device(), c.target_w, c.target_h, 0.0f, 0.0f,
                           0.0f, 0.0f);
    const float tile_px = Config::Rendering::TILE_SIZE * c.zoom;
    drawMask(gpu, target, renderer, gpu_buf, mask, c.target_w, c.target_h,
             c.zoom, c.origin_px, {0, 0}, {0, 0, 0, 0}, false, 0.0f);
    require(gpu_buf.hasActiveFloors() && gpu_buf.floors().size() == 1u,
            "Expected exactly 1 floor slice");
    const auto px = target.readRgba();

    // Sample top perimeter right at chunk seam x=32 vs adjacent x=30 (away from seam).
    const int seam_x =
        static_cast<int>(std::floor(c.origin_px.x + 32.0f * tile_px));
    const int near_x =
        static_cast<int>(std::floor(c.origin_px.x + 30.0f * tile_px));
    const int top_y = static_cast<int>(std::floor(c.origin_px.y));
    const auto p_seam_edge =
        sampleTopDownRgba(px, c.target_w, c.target_h, seam_x, top_y);
    const auto p_near_edge =
        sampleTopDownRgba(px, c.target_w, c.target_h, near_x, top_y);
    require(p_seam_edge[3] > 200u && p_seam_edge[0] > 180u,
            std::string("Missing outline core at chunk seam x=31|32 @ ") +
                c.label);
    require(std::abs(int(p_seam_edge[0]) - int(p_near_edge[0])) <= 20 &&
                std::abs(int(p_seam_edge[3]) - int(p_near_edge[3])) <= 20,
            std::string("Outline discontinuity across chunk seam @ ") + c.label);

    // Sample interior right on chunk seam x=31|32 (and 4-way corner y=31|32
    // when in view): MUST NOT draw a false internal outline border.
    const int mid_y =
        static_cast<int>(std::floor(c.origin_px.y + 32.0f * tile_px));
    const int int_y = std::min(mid_y, c.target_h / 2);
    require(int_y > top_y + 10 && int_y < c.target_h - 6,
            std::string("Interior seam sample out of expected band @ ") +
                c.label);
    const auto p_seam_int =
        sampleTopDownRgba(px, c.target_w, c.target_h, seam_x, int_y);
    require(p_seam_int[3] > 30u && p_seam_int[0] < 130u,
            std::string("False interior border detected on chunk seam @ ") +
                c.label);

    // Bottom edge y=63 tests POOLED|POOLED seam continuity at x=31|32; floor()
    // selects the pixel whose center (y+0.5) lies within 0.5 px of the edge.
    const int bot_y =
        static_cast<int>(std::floor(c.origin_px.y + 63.0f * tile_px));
    if (bot_y > int_y + 10 && bot_y < c.target_h - 4) {
      const auto p_bot_seam =
          sampleTopDownRgba(px, c.target_w, c.target_h, seam_x, bot_y);
      const auto p_bot_near =
          sampleTopDownRgba(px, c.target_w, c.target_h, near_x, bot_y);
      require(p_bot_seam[3] > 200u && p_bot_seam[0] > 180u,
              std::string("Missing bottom POOLED|POOLED core at seam @ ") +
                  c.label);
      require(std::abs(int(p_bot_seam[0]) - int(p_bot_near[0])) <= 20 &&
                  std::abs(int(p_bot_seam[3]) - int(p_bot_near[3])) <= 20,
              std::string("Bottom POOLED|POOLED seam discontinuity @ ") +
                  c.label);
    }
  }

  gpu_buf.shutdown();
  std::cout << "[PASS] Chunk-seam halo & core continuity across x=31|32 at 2%, 25%, 100% zoom\n";
}

// 2. Rigid uMaskOriginTile translation incurs 0 B GPU upload and moves mask cleanly.
void testRigidOriginZeroUpload(GpuHarness &gpu,
                               Rendering::TileMaskOverlayRenderer &renderer) {
  Domain::ChunkTileMask local_mask;
  for (int32_t y = -2; y <= 2; ++y) {
    local_mask.stampRowSpan(y, -2, 2, 0);
  }

  Rendering::TileMaskGpuBuffer gpu_buf;
  OffscreenTarget target(gpu.device(), 256, 256, 0.0f, 0.0f, 0.0f, 0.0f);

  // Frame 1: upload at anchor (10, 10)
  {
    gpu.runSingleFrame(target.target, [&](Rendering::GpuFrameContext &frame,
                                          SDL_GPUCommandBuffer *cmd) {
      const size_t uploaded = gpu_buf.sync(frame, local_mask);
      require(uploaded > 0u && gpu_buf.hasActiveFloors(),
              "Initial sync must upload mask buffers");
      require(frame.flushPendingOverlayUploads(),
              "Frame 1 flushPendingOverlayUploads failed");
      gpu.staging.unmapAll();

      const auto slice = gpu_buf.floors()[0];
      const auto dp =
          makeParams(slice, 256, 256, 0.25f, {0.0f, 0.0f}, {10, 10});
      const SDL_GPUColorTargetInfo ct =
          target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 0.0f, true);
      SDL_GPURenderPass *rp = frame.beginSwapchainRenderPass(ct, nullptr);
      require(rp != nullptr, "Frame 1 beginSwapchainRenderPass failed");
      renderer.draw(cmd, rp, target.target.format(), gpu_buf, dp);
      frame.endSwapchainRenderPass();
    });
  }
  const auto px_a = target.readRgba();
  // Anchor (10,10) @ zoom=0.25 -> tile_px=8 -> center at (84, 84)
  require(sampleTopDownRgba(px_a, 256, 256, 84, 84)[3] > 30u,
          "Rigid mask missing at initial anchor (10,10)");
  require(sampleTopDownRgba(px_a, 256, 256, 164, 164)[3] == 0u,
          "Unexpected pixels at (20,20) before moving anchor");

  // Frame 2: translate anchor to (20, 20) -> MUST upload 0 bytes and exercise
  // the real ImGui render-pass callback path (recordImGuiCallback).
  {
    gpu.runSingleFrame(target.target, [&](Rendering::GpuFrameContext &frame,
                                          SDL_GPUCommandBuffer *) {
      const size_t uploaded = gpu_buf.sync(frame, local_mask);
      require(uploaded == 0u && gpu_buf.hasActiveFloors(),
              "Rigid cursor move must upload 0 bytes to GPU");
      require(frame.flushPendingOverlayUploads(),
              "Frame 2 flushPendingOverlayUploads failed");

      const auto slice = gpu_buf.floors()[0];
      const auto dp =
          makeParams(slice, 256, 256, 0.25f, {0.0f, 0.0f}, {20, 20});
      const SDL_GPUColorTargetInfo ct =
          target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 0.0f, true);
      SDL_GPURenderPass *rp = frame.beginSwapchainRenderPass(ct, nullptr);
      require(rp != nullptr, "Frame 2 beginSwapchainRenderPass failed");
      renderer.recordImGuiCallback(frame, gpu_buf, dp);
      frame.endSwapchainRenderPass();
    });
  }
  const auto px_b = target.readRgba();
  require(sampleTopDownRgba(px_b, 256, 256, 84, 84)[3] == 0u,
          "Old anchor (10,10) should be empty after rigid translation");
  require(sampleTopDownRgba(px_b, 256, 256, 164, 164)[3] > 30u,
          "Rigid mask missing at translated anchor (20,20)");

  gpu_buf.shutdown();
  std::cout << "[PASS] Rigid uMaskOriginTile translation with 0 B GPU upload\n";
}

// 3. uMapBoundsTiles clipping wraps perimeter cleanly at map boundary.
void testMapBoundsClipping(GpuHarness &gpu,
                           Rendering::TileMaskOverlayRenderer &renderer) {
  Domain::ChunkTileMask local_mask;
  for (int32_t y = -4; y <= 4; ++y) {
    local_mask.stampRowSpan(y, -4, 4, 0);
  }

  Rendering::TileMaskGpuBuffer gpu_buf;

  OffscreenTarget target(gpu.device(), 256, 256, 0.0f, 0.0f, 0.0f, 0.0f);
  // Anchor at (1, 1) with map bounds [0, 0, 16, 16) at zoom=0.5 (tile_px=16),
  // world origin at screen (96, 96). Tiles with x < 0 or y < 0 must be clipped,
  // and a perimeter core must wrap cleanly along x = 0 (screen x = 96).
  drawMask(gpu, target, renderer, gpu_buf, local_mask, 256, 256, 0.5f,
           {96.0f, 96.0f}, {1, 1}, {0, 0, 16, 16}, false, 0.0f, true);
  const auto px = target.readRgba();

  // Well outside map x = -2 (screen x = 96 - 32 = 64, y = 128) -> transparent!
  require(sampleTopDownRgba(px, 256, 256, 64, 128)[3] == 0u,
          "Out-of-map-bounds tiles must be clipped to transparent");
  // Right along clipped map edge x = 0 (screen x = 96, y = 128) -> crisp core!
  const auto p_edge = sampleTopDownRgba(px, 256, 256, 96, 128);
  require(p_edge[3] > 200u && p_edge[0] > 180u,
          "Perimeter core must wrap cleanly along uMapBoundsTiles edge x=0");
  // Inside valid map area (x = 2, y = 2 -> screen (136, 136)) -> interior fill!
  const auto p_in = sampleTopDownRgba(px, 256, 256, 136, 136);
  require(p_in[3] > 30u, "In-bounds interior tiles must remain visible");

  gpu_buf.shutdown();
  std::cout << "[PASS] uMapBoundsTiles edge clamping and wrapped perimeter\n";
}

// 4. Modern vs Classic mode styling + incremental dirty-chunk upload.
void testClassicVsModernAndIncrementalUpdate(
    GpuHarness &gpu, Rendering::TileMaskOverlayRenderer &renderer) {
  Domain::ChunkTileMask mask;
  for (int32_t y = 2; y <= 6; ++y) {
    mask.stampRowSpan(y, 2, 6, 7);
  }

  Rendering::TileMaskGpuBuffer gpu_buf;

  OffscreenTarget target_modern(gpu.device(), 256, 256, 0.0f, 0.0f, 0.0f, 0.0f);
  OffscreenTarget target_classic(gpu.device(), 256, 256, 0.0f, 0.0f, 0.0f,
                                 0.0f);

  drawMask(gpu, target_modern, renderer, gpu_buf, mask, 256, 256, 0.5f,
           {16.0f, 16.0f}, {0, 0}, {0, 0, 0, 0}, false, 0.0f);
  drawMask(gpu, target_classic, renderer, gpu_buf, mask, 256, 256, 0.5f,
           {16.0f, 16.0f}, {0, 0}, {0, 0, 0, 0}, true, 0.0f);

  const auto px_m = target_modern.readRgba();
  const auto px_c = target_classic.readRgba();

  // Tile edge x=2 -> screen x = 16 + 32 = 48.
  // 2 px outside the edge (x = 46, y = 80): Modern has dark halo (alpha > 0),
  // Classic has halo_width=0 so alpha == 0!
  const auto p_m_halo = sampleTopDownRgba(px_m, 256, 256, 46, 80);
  const auto p_c_halo = sampleTopDownRgba(px_c, 256, 256, 46, 80);
  require(p_m_halo[3] > 20u, "Modern mode must render outer halo around core");
  require(p_c_halo[3] == 0u,
          "Classic mode (halo_a=0, halo_w=0) must not emit halo pixels");

  // Directly on the edge (x = 48, y = 80): BOTH Modern and Classic draw core!
  require(sampleTopDownRgba(px_m, 256, 256, 48, 80)[0] > 180u &&
              sampleTopDownRgba(px_c, 256, 256, 48, 80)[0] > 180u,
          "Both Modern and Classic must render outline core on tile edge");

  // Incremental mutation: add 1 tile in same chunk -> tiny incremental upload
  // (128 B chunk slot, NOT full rebuild) and new tile becomes visible.
  mask.set(8, 4, 7);
  gpu.runSingleFrame([&](Rendering::GpuFrameContext &frame,
                         SDL_GPUCommandBuffer *cmd) {
    const size_t inc_bytes = gpu_buf.sync(frame, mask);
    require(gpu_buf.hasActiveFloors(), "Incremental sync failed");
    require(inc_bytes == Rendering::TileMaskGpuBuffer::kBytesPerChunk,
            "Single-chunk incremental edit should upload exactly 128 B (got " +
                std::to_string(inc_bytes) + ")");
    require(frame.flushPendingOverlayUploads(), "Incremental flush failed");
    gpu.staging.unmapAll();

    const auto cur_slice = gpu_buf.floors()[0];
    const auto dp_inc =
        makeParams(cur_slice, 256, 256, 0.5f, {16.0f, 16.0f}, {0, 0},
                   {0, 0, 0, 0}, true, 0.0f);
    const SDL_GPUColorTargetInfo ct =
        target_classic.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 0.0f,
                                                       true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    renderer.draw(cmd, rp, target_classic.target.format(), gpu_buf, dp_inc);
    SDL_EndGPURenderPass(rp);
  });
  const auto px_inc = target_classic.readRgba();
  // Tile (8, 4) -> screen x in [144..160), y in [80..96) -> center (152, 88)
  require(sampleTopDownRgba(px_inc, 256, 256, 152, 88)[3] > 30u,
          "Incrementally added tile (8,4) must render after 128 B delta sync");

  gpu_buf.shutdown();
  std::cout << "[PASS] Classic vs Modern styling & 128 B incremental delta sync\n";
}

} // namespace

TME_TEST_MAIN(TileMaskOverlayTests) {
  try {
    GpuHarness gpu;
    Rendering::TileMaskOverlayRenderer renderer;
    require(renderer.initialize(gpu.device(), gpu.pipelines),
            "TileMaskOverlayRenderer::initialize failed");

    testChunkSeamContinuityAcrossZooms(gpu, renderer);
    testRigidOriginZeroUpload(gpu, renderer);
    testMapBoundsClipping(gpu, renderer);
    testClassicVsModernAndIncrementalUpdate(gpu, renderer);

    renderer.shutdown();
    gpu.assertZeroValidationErrors();
    std::cout << "TileMaskOverlayTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "TileMaskOverlayTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
