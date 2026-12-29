#include "Rendering/Overlays/TileMaskOverlayRenderer.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

struct alignas(16) TileMaskVertexUniforms {
  glm::vec4 quad_screen_px{0.0f};
  glm::vec2 viewport_size_px{0.0f};
  glm::vec2 display_pos_px{0.0f};
  glm::vec2 ref_tile_screen_px{0.0f};
  float tile_screen_px = 32.0f;
  float _pad0 = 0.0f;
};
static_assert(sizeof(TileMaskVertexUniforms) == 48,
              "TileMaskVertexUniforms must match 48B VS cbuffer");

struct alignas(16) TileMaskFragmentUniforms {
  glm::vec4 wash_color{0.0f};
  glm::vec4 hatch_color{0.0f};
  glm::vec4 halo_color{0.0f};
  glm::vec4 core_color{0.0f};
  glm::ivec4 map_bounds_tiles{0, 0, 0, 0};
  glm::ivec2 page_grid_size{0, 0};
  glm::ivec2 page_min_chunk{0, 0};
  glm::ivec2 mask_origin_tile{0, 0};
  uint32_t page_table_offset = 0u;
  uint32_t pool_slot_count = 0u;
  float tile_screen_px = 32.0f;
  float zoom = 1.0f;
  float hatch_period_world_px = 4.0f;
  float hatch_width_px = 1.0f;
  float hatch_phase_world_px = 0.0f;
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  float outset_px = 0.0f;
  int32_t search_radius = 1;
  int32_t _pad0 = 0;
  int32_t _pad1 = 0;
  int32_t _pad2 = 0;
};
static_assert(sizeof(TileMaskFragmentUniforms) == 160,
              "TileMaskFragmentUniforms must match 160B FS cbuffer");

[[nodiscard]] float computeHatchPhaseWorldPx(const glm::ivec2 &page_min_chunk,
                                             const glm::ivec2 &mask_origin_tile,
                                             float period_world_px) noexcept {
  if (!(period_world_px > 0.0f)) {
    return 0.0f;
  }
  const int64_t ref_wx =
      static_cast<int64_t>(page_min_chunk.x) * Domain::Chunk::SIZE +
      static_cast<int64_t>(mask_origin_tile.x);
  const int64_t ref_wy =
      static_cast<int64_t>(page_min_chunk.y) * Domain::Chunk::SIZE +
      static_cast<int64_t>(mask_origin_tile.y);
  const double sum_px =
      static_cast<double>(ref_wx + ref_wy) *
      static_cast<double>(Config::Rendering::TILE_SIZE);
  const double period = static_cast<double>(period_world_px);
  double phase = std::fmod(sum_px, period);
  if (phase < 0.0) {
    phase += period;
  }
  return static_cast<float>(phase);
}

} // namespace

bool TileMaskOverlayRenderer::initialize(GpuDevice &device,
                                         GpuPipelineCache &pipelines) {
  shutdown();
  if (!device.isValid() || !pipelines.isInitialized()) {
    return false;
  }

  static constexpr std::array<float, 8> kQuadVerts = {
      0.0f, 0.0f,
      1.0f, 0.0f,
      0.0f, 1.0f,
      1.0f, 1.0f,
  };

  SDL_GPUBufferCreateInfo vb_info{};
  vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  vb_info.size = static_cast<Uint32>(sizeof(kQuadVerts));

  GpuBuffer vb(device.handle(),
               SDL_CreateGPUBuffer(device.handle(), &vb_info));
  if (!vb) {
    spdlog::error("TileMaskOverlayRenderer: SDL_CreateGPUBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  if (!device.uploadBufferImmediate(vb.get(), kQuadVerts.data(),
                                    static_cast<uint32_t>(sizeof(kQuadVerts)))) {
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;
  quad_vbo_ = std::move(vb);
  initialized_ = true;
  return true;
}

void TileMaskOverlayRenderer::shutdown() noexcept {
  quad_vbo_.reset();
  device_ = nullptr;
  pipelines_ = nullptr;
  initialized_ = false;
}

void TileMaskOverlayRenderer::draw(SDL_GPUCommandBuffer *cmd,
                                   SDL_GPURenderPass *render_pass,
                                   SDL_GPUTextureFormat target_format,
                                   const TileMaskGpuBuffer &gpu_buffer,
                                   const TileMaskDrawParams &params) const {
  if (!initialized_ || cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      !gpu_buffer.hasGpuBuffers() || params.page_grid_size.x <= 0 ||
      params.page_grid_size.y <= 0 || !(params.zoom > 0.0f) ||
      params.display_size_px.x <= 0.0f || params.display_size_px.y <= 0.0f ||
      params.fb_size_px.x <= 0 || params.fb_size_px.y <= 0) {
    return;
  }

  const int sx0 = std::clamp(
      static_cast<int>(std::floor(
          (params.scissor_screen_px.x - params.display_pos_px.x) *
          params.fb_scale.x)),
      0, params.fb_size_px.x);
  const int sy0 = std::clamp(
      static_cast<int>(std::floor(
          (params.scissor_screen_px.y - params.display_pos_px.y) *
          params.fb_scale.y)),
      0, params.fb_size_px.y);
  const int sx1 = std::clamp(
      static_cast<int>(std::ceil(
          (params.scissor_screen_px.z - params.display_pos_px.x) *
          params.fb_scale.x)),
      0, params.fb_size_px.x);
  const int sy1 = std::clamp(
      static_cast<int>(std::ceil(
          (params.scissor_screen_px.w - params.display_pos_px.y) *
          params.fb_scale.y)),
      0, params.fb_size_px.y);
  if (sx1 <= sx0 || sy1 <= sy0) {
    return;
  }

  SDL_GPUGraphicsPipeline *pso =
      pipelines_->getOrCreate(PipelineId::TileMaskOverlay, target_format);
  if (pso == nullptr) {
    return;
  }

  const float tile_screen_px = Config::Rendering::TILE_SIZE * params.zoom;
  const float max_stroke_w =
      std::max(params.halo_width_px, params.core_width_px);
  const float reach_px =
      std::max(0.0f, params.outset_px) + 0.5f * max_stroke_w + 0.5f;
  const int max_r = std::clamp(params.max_search_radius, 1, 8);
  const int search_r = std::clamp(
      static_cast<int>(std::ceil(reach_px / std::max(tile_screen_px, 0.25f))),
      1, max_r);

  const TileMaskVertexUniforms vs_ubo{
      .quad_screen_px = params.quad_screen_px,
      .viewport_size_px = params.display_size_px,
      .display_pos_px = params.display_pos_px,
      .ref_tile_screen_px = params.ref_tile_screen_px,
      .tile_screen_px = tile_screen_px,
      ._pad0 = 0.0f,
  };

  const TileMaskFragmentUniforms fs_ubo{
      .wash_color = params.wash_color,
      .hatch_color = params.hatch_color,
      .halo_color = params.halo_color,
      .core_color = params.core_color,
      .map_bounds_tiles = params.map_bounds_tiles,
      .page_grid_size = params.page_grid_size,
      .page_min_chunk = params.page_min_chunk,
      .mask_origin_tile = params.mask_origin_tile,
      .page_table_offset = params.page_table_offset,
      .pool_slot_count = gpu_buffer.poolSlotCount(),
      .tile_screen_px = tile_screen_px,
      .zoom = params.zoom,
      .hatch_period_world_px = params.hatch_period_world_px,
      .hatch_width_px = params.hatch_width_px,
      .hatch_phase_world_px = computeHatchPhaseWorldPx(
          params.page_min_chunk, params.mask_origin_tile,
          params.hatch_period_world_px),
      .halo_width_px = params.halo_width_px,
      .core_width_px = params.core_width_px,
      .outset_px = params.outset_px,
      .search_radius = search_r,
      ._pad0 = 0,
      ._pad1 = 0,
      ._pad2 = 0,
  };

  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  const SDL_GPUViewport viewport{
      .x = 0.0f,
      .y = 0.0f,
      .w = static_cast<float>(params.fb_size_px.x),
      .h = static_cast<float>(params.fb_size_px.y),
      .min_depth = 0.0f,
      .max_depth = 1.0f,
  };
  SDL_SetGPUViewport(render_pass, &viewport);

  const SDL_Rect scissor{sx0, sy0, sx1 - sx0, sy1 - sy0};
  SDL_SetGPUScissor(render_pass, &scissor);

  SDL_PushGPUVertexUniformData(cmd, 0u, &vs_ubo, sizeof(vs_ubo));
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));

  const std::array<SDL_GPUBuffer *, 2> storage_bufs = {
      gpu_buffer.chunkPoolHandle(),
      gpu_buffer.pageTableHandle(),
  };
  SDL_BindGPUFragmentStorageBuffers(render_pass, 0u, storage_bufs.data(),
                                    static_cast<Uint32>(storage_bufs.size()));

  const SDL_GPUBufferBinding vb_binding{
      .buffer = quad_vbo_.get(),
      .offset = 0u,
  };
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, 4u, 1u, 0u, 0u);
}

void TileMaskOverlayRenderer::recordImGuiCallback(
    const GpuFrameContext &frame_ctx, const TileMaskGpuBuffer &gpu_buffer,
    const TileMaskDrawParams &params) const {
  draw(frame_ctx.commandBuffer(), frame_ctx.activeSwapchainRenderPass(),
       frame_ctx.swapchainFormat(), gpu_buffer, params);
}

} // namespace MapEditor::Rendering
