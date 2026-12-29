#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"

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

struct alignas(16) SilhouetteVertexUniforms {
  glm::vec4 quad_screen_px{0.0f};
  glm::vec2 viewport_size_px{0.0f};
  glm::vec2 display_pos_px{0.0f};
  glm::vec2 mask_origin_px{0.0f};
  float cell_screen_px = 1.0f;
  float step_world_px = 1.0f;
};
static_assert(sizeof(SilhouetteVertexUniforms) == 48,
              "SilhouetteVertexUniforms must match 48B VS cbuffer");

struct alignas(16) SilhouetteFragmentUniforms {
  glm::vec4 wash_color{0.0f};
  glm::vec4 hatch_color{0.0f};
  glm::vec4 halo_color{0.0f};
  glm::vec4 core_color{0.0f};
  glm::ivec2 mask_size{0, 0};
  glm::vec2 mask_world_min_px{0.0f};
  float zoom = 1.0f;
  float cell_screen_px = 1.0f;
  float hatch_period_world_px = 4.0f;
  float hatch_width_px = 1.0f;
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  int32_t search_radius = 1;
  int32_t max_search_radius = 4;
};
static_assert(sizeof(SilhouetteFragmentUniforms) == 112,
              "SilhouetteFragmentUniforms must match 112B FS cbuffer");

} // namespace

bool SilhouetteOverlayRenderer::initialize(GpuDevice &device,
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
    spdlog::error("SilhouetteOverlayRenderer: SDL_CreateGPUBuffer failed: {}",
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

void SilhouetteOverlayRenderer::shutdown() noexcept {
  quad_vbo_.reset();
  device_ = nullptr;
  pipelines_ = nullptr;
  initialized_ = false;
}

void SilhouetteOverlayRenderer::draw(SDL_GPUCommandBuffer *cmd,
                                     SDL_GPURenderPass *render_pass,
                                     SDL_GPUTextureFormat target_format,
                                     const SilhouetteMaskTexture &mask_tex,
                                     const SilhouetteDrawParams &params) const {
  if (!initialized_ || cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID || !mask_tex.hasMask() ||
      !(params.zoom > 0.0f) || !(params.step_world_px > 0.0f) ||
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
      pipelines_->getOrCreate(PipelineId::SilhouetteOverlay, target_format);
  if (pso == nullptr) {
    return;
  }

  const float cell_screen_px = params.step_world_px * params.zoom;
  const int max_r = std::clamp(params.max_search_radius, 1, 8);
  const int search_r = std::clamp(
      static_cast<int>(std::ceil((0.5f * params.halo_width_px + 0.5f) /
                                 std::max(cell_screen_px, 0.25f))),
      1, max_r);

  const SilhouetteVertexUniforms vs_ubo{
      .quad_screen_px = params.quad_screen_px,
      .viewport_size_px = params.display_size_px,
      .display_pos_px = params.display_pos_px,
      .mask_origin_px = params.mask_origin_screen_px,
      .cell_screen_px = cell_screen_px,
      .step_world_px = params.step_world_px,
  };

  const SilhouetteFragmentUniforms fs_ubo{
      .wash_color = params.wash_color,
      .hatch_color = params.hatch_color,
      .halo_color = params.halo_color,
      .core_color = params.core_color,
      .mask_size = {mask_tex.width(), mask_tex.height()},
      .mask_world_min_px = params.mask_world_min_px,
      .zoom = params.zoom,
      .cell_screen_px = cell_screen_px,
      .hatch_period_world_px = params.hatch_period_world_px,
      .hatch_width_px = params.hatch_width_px,
      .halo_width_px = params.halo_width_px,
      .core_width_px = params.core_width_px,
      .search_radius = search_r,
      .max_search_radius = max_r,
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

  const SDL_GPUTextureSamplerBinding sampler_binding{
      .texture = mask_tex.handle(),
      .sampler = device_->nearestClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &sampler_binding, 1u);

  const SDL_GPUBufferBinding vb_binding{
      .buffer = quad_vbo_.get(),
      .offset = 0u,
  };
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, 4u, 1u, 0u, 0u);
}

void SilhouetteOverlayRenderer::draw(SDL_GPURenderPass *render_pass,
                                     SDL_GPUTextureFormat target_format,
                                     const SilhouetteMaskTexture &mask_tex,
                                     const SilhouetteDrawParams &params,
                                     SDL_GPUCommandBuffer *cmd) const {
  draw(cmd, render_pass, target_format, mask_tex, params);
}

void SilhouetteOverlayRenderer::drawFromImGuiCallback(
    const SilhouetteMaskTexture &mask_tex, const SilhouetteDrawParams &params,
    SDL_GPUTextureFormat target_format, SDL_GPURenderPass *render_pass,
    SDL_GPUCommandBuffer *cmd) const {
  draw(cmd, render_pass, target_format, mask_tex, params);
}

void SilhouetteOverlayRenderer::recordImGuiCallback(
    const GpuFrameContext &frame_ctx, const SilhouetteMaskTexture &mask_tex,
    const SilhouetteDrawParams &params) const {
  drawFromImGuiCallback(mask_tex, params, frame_ctx.swapchainFormat(),
                        frame_ctx.activeSwapchainRenderPass(),
                        frame_ctx.commandBuffer());
}

} // namespace MapEditor::Rendering
