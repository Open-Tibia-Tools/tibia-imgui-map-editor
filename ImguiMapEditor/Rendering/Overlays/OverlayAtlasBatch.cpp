#include "Rendering/Overlays/OverlayAtlasBatch.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

struct alignas(16) SpriteBatchFragmentUniforms {
  glm::vec4 global_tint{1.0f};
  int32_t show_technical_items = 0;
  int32_t show_invalid_tiles = 0;
  int32_t show_invalid_zones = 0;
  int32_t show_houses = 0;
  int32_t ext_house_shader = 0;
  uint32_t current_house_id = 0u;
  int32_t show_blocking = 0;
  int32_t ext_pathing_shader = 0;
  int32_t show_towns = 0;
  int32_t pad0[3] = {0, 0, 0};
};
static_assert(sizeof(SpriteBatchFragmentUniforms) == 64,
              "SpriteBatchFragmentUniforms must match 64B FS cbuffer");

} // namespace

bool OverlayAtlasBatch::initialize(GpuDevice &device,
                                   GpuPipelineCache &pipelines,
                                   GpuStagingRing *staging_ring) {
  shutdown();
  if (!device.isValid() || !pipelines.isInitialized()) {
    return false;
  }

  static constexpr std::array<float, 16> kQuadVerts = {
      0.0f, 0.0f, 0.0f, 0.0f,
      1.0f, 0.0f, 1.0f, 0.0f,
      1.0f, 1.0f, 1.0f, 1.0f,
      0.0f, 1.0f, 0.0f, 1.0f,
  };
  static constexpr std::array<uint32_t, 6> kIndices = {0u, 1u, 2u, 2u, 3u, 0u};

  SDL_GPUBufferCreateInfo vb_info{};
  vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  vb_info.size = static_cast<Uint32>(sizeof(kQuadVerts));
  GpuBuffer qvb(device.handle(),
                SDL_CreateGPUBuffer(device.handle(), &vb_info));
  if (!qvb ||
      !device.uploadBufferImmediate(qvb.get(), kQuadVerts.data(),
                                    static_cast<uint32_t>(sizeof(kQuadVerts)))) {
    return false;
  }

  SDL_GPUBufferCreateInfo ib_info{};
  ib_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
  ib_info.size = static_cast<Uint32>(sizeof(kIndices));
  GpuBuffer ebo(device.handle(),
                SDL_CreateGPUBuffer(device.handle(), &ib_info));
  if (!ebo ||
      !device.uploadBufferImmediate(ebo.get(), kIndices.data(),
                                    static_cast<uint32_t>(sizeof(kIndices)))) {
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;
  staging_ring_ = staging_ring;
  quad_vbo_ = std::move(qvb);
  ebo_ = std::move(ebo);
  initialized_ = true;
  return true;
}

void OverlayAtlasBatch::shutdown() noexcept {
  instance_vbo_.reset();
  ebo_.reset();
  quad_vbo_.reset();
  gpu_capacity_ = 0;
  instance_count_ = 0;
  staging_ring_ = nullptr;
  pipelines_ = nullptr;
  device_ = nullptr;
  initialized_ = false;
}

bool OverlayAtlasBatch::ensureInstanceCapacity(size_t required_instances) {
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }
  if (required_instances <= gpu_capacity_ && instance_vbo_.isValid()) {
    return true;
  }
  const size_t new_capacity = std::max<size_t>(
      required_instances, std::max<size_t>(256u, gpu_capacity_ * 2u));
  const uint64_t bytes64 =
      static_cast<uint64_t>(new_capacity) * sizeof(SpriteInstance);
  if (bytes64 == 0u || bytes64 > UINT32_MAX) {
    return false;
  }

  SDL_GPUBufferCreateInfo buf_info{};
  buf_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  buf_info.size = static_cast<Uint32>(bytes64);
  GpuBuffer created(device_->handle(),
                    SDL_CreateGPUBuffer(device_->handle(), &buf_info));
  if (!created) {
    spdlog::error("OverlayAtlasBatch: SDL_CreateGPUBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  instance_vbo_ = std::move(created);
  gpu_capacity_ = new_capacity;
  return true;
}

bool OverlayAtlasBatch::prepare(GpuFrameContext &frame_ctx,
                                std::span<const SpriteInstance> instances) {
  instance_count_ = instances.size();
  if (instance_count_ == 0u) {
    return true;
  }
  if (!initialized_ || !ensureInstanceCapacity(instance_count_)) {
    instance_count_ = 0;
    return false;
  }

  GpuStagingRing *ring =
      frame_ctx.stagingRing() ? frame_ctx.stagingRing() : staging_ring_;
  if (ring == nullptr) {
    instance_count_ = 0;
    return false;
  }

  const uint64_t bytes64 = instance_count_ * sizeof(SpriteInstance);
  if (bytes64 > UINT32_MAX) {
    instance_count_ = 0;
    return false;
  }
  const uint32_t bytes = static_cast<uint32_t>(bytes64);
  const GpuStagingRing::Allocation alloc = ring->allocate(bytes, 16u);
  if (!alloc.isValid()) {
    instance_count_ = 0;
    return false;
  }
  std::memcpy(alloc.cpu_ptr, instances.data(), bytes);

  SDL_GPUBuffer *dst_buf = instance_vbo_.get();
  frame_ctx.enqueueOverlayUpload(
      [dst_buf, alloc, bytes](SDL_GPUCopyPass *copy_pass, GpuStagingRing &) {
        const SDL_GPUTransferBufferLocation src{
            .transfer_buffer = alloc.transfer_buffer,
            .offset = alloc.offset,
        };
        const SDL_GPUBufferRegion dst{
            .buffer = dst_buf,
            .offset = 0u,
            .size = bytes,
        };
        SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
      });
  return true;
}

bool OverlayAtlasBatch::prepare(SDL_GPUCopyPass *copy_pass,
                                GpuStagingRing &staging,
                                std::span<const SpriteInstance> instances) {
  instance_count_ = instances.size();
  if (instance_count_ == 0u) {
    return true;
  }
  if (!initialized_ || copy_pass == nullptr ||
      !ensureInstanceCapacity(instance_count_)) {
    instance_count_ = 0;
    return false;
  }
  const uint64_t bytes64 = instance_count_ * sizeof(SpriteInstance);
  if (bytes64 > UINT32_MAX) {
    instance_count_ = 0;
    return false;
  }
  const uint32_t bytes = static_cast<uint32_t>(bytes64);
  const GpuStagingRing::Allocation alloc = staging.allocate(bytes, 16u);
  if (!alloc.isValid()) {
    instance_count_ = 0;
    return false;
  }
  std::memcpy(alloc.cpu_ptr, instances.data(), bytes);
  staging.unmapAll();

  const SDL_GPUTransferBufferLocation src{
      .transfer_buffer = alloc.transfer_buffer,
      .offset = alloc.offset,
  };
  const SDL_GPUBufferRegion dst{
      .buffer = instance_vbo_.get(),
      .offset = 0u,
      .size = bytes,
  };
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
  return true;
}

bool OverlayAtlasBatch::uploadImmediate(
    std::span<const SpriteInstance> instances) {
  instance_count_ = instances.size();
  if (instance_count_ == 0u) {
    return true;
  }
  if (!initialized_ || !ensureInstanceCapacity(instance_count_)) {
    instance_count_ = 0;
    return false;
  }
  const uint64_t bytes64 = instance_count_ * sizeof(SpriteInstance);
  if (bytes64 > UINT32_MAX) {
    instance_count_ = 0;
    return false;
  }
  if (!device_->uploadBufferImmediate(instance_vbo_.get(), instances.data(),
                                      static_cast<uint32_t>(bytes64))) {
    instance_count_ = 0;
    return false;
  }
  return true;
}

void OverlayAtlasBatch::record(
    SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
    SDL_GPUTextureFormat target_format, SDL_GPUTexture *atlas_tex,
    const glm::mat4 &mvp, const glm::ivec4 &scissor_screen_px,
    const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
    const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
    const glm::vec4 &global_tint, bool accumulate_alpha) const {
  if (!initialized_ || cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID || atlas_tex == nullptr ||
      first_instance >= instance_count_ || count == 0u ||
      fb_size_px.x <= 0 || fb_size_px.y <= 0 || !instance_vbo_.isValid()) {
    return;
  }

  const int sx0 = std::clamp(
      static_cast<int>(std::floor(
          (scissor_screen_px.x - display_pos_px.x) * fb_scale.x)),
      0, fb_size_px.x);
  const int sy0 = std::clamp(
      static_cast<int>(std::floor(
          (scissor_screen_px.y - display_pos_px.y) * fb_scale.y)),
      0, fb_size_px.y);
  const int sx1 = std::clamp(
      static_cast<int>(std::ceil(
          (scissor_screen_px.z - display_pos_px.x) * fb_scale.x)),
      0, fb_size_px.x);
  const int sy1 = std::clamp(
      static_cast<int>(std::ceil(
          (scissor_screen_px.w - display_pos_px.y) * fb_scale.y)),
      0, fb_size_px.y);
  if (sx1 <= sx0 || sy1 <= sy0) {
    return;
  }

  const PipelineId pso_id = accumulate_alpha
                                ? PipelineId::SpriteBatchAccumulate
                                : PipelineId::SpriteBatchPreserveDest;
  SDL_GPUGraphicsPipeline *pso = pipelines_->getOrCreate(pso_id, target_format);
  if (pso == nullptr) {
    return;
  }

  const size_t clamped = std::min(count, instance_count_ - first_instance);

  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  const SDL_GPUViewport viewport{
      .x = 0.0f,
      .y = 0.0f,
      .w = static_cast<float>(fb_size_px.x),
      .h = static_cast<float>(fb_size_px.y),
      .min_depth = 0.0f,
      .max_depth = 1.0f,
  };
  SDL_SetGPUViewport(render_pass, &viewport);

  const SDL_Rect scissor{sx0, sy0, sx1 - sx0, sy1 - sy0};
  SDL_SetGPUScissor(render_pass, &scissor);

  SDL_PushGPUVertexUniformData(cmd, 0u, &mvp, sizeof(mvp));

  const SpriteBatchFragmentUniforms fs_ubo{.global_tint = global_tint};
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));

  const SDL_GPUTextureSamplerBinding sampler_binding{
      .texture = atlas_tex,
      .sampler = device_->nearestClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &sampler_binding, 1u);

  const std::array<SDL_GPUBufferBinding, 2> vb_bindings = {{
      {.buffer = quad_vbo_.get(), .offset = 0u},
      {.buffer = instance_vbo_.get(),
       .offset = static_cast<Uint32>(first_instance * sizeof(SpriteInstance))},
  }};
  SDL_BindGPUVertexBuffers(render_pass, 0u, vb_bindings.data(),
                           static_cast<Uint32>(vb_bindings.size()));

  const SDL_GPUBufferBinding ib_binding{.buffer = ebo_.get(), .offset = 0u};
  SDL_BindGPUIndexBuffer(render_pass, &ib_binding,
                         SDL_GPU_INDEXELEMENTSIZE_32BIT);

  SDL_DrawGPUIndexedPrimitives(render_pass, 6u, static_cast<Uint32>(clamped),
                               0u, 0, 0u);
}

void OverlayAtlasBatch::record(
    SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
    SDL_GPUTextureFormat target_format, Core::TextureHandle atlas_tex,
    const glm::mat4 &mvp, const glm::ivec4 &scissor_screen_px,
    const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
    const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
    const glm::vec4 &global_tint, bool accumulate_alpha) const {
  auto *raw_tex =
      reinterpret_cast<SDL_GPUTexture *>(static_cast<uintptr_t>(atlas_tex.raw));
  record(cmd, render_pass, target_format, raw_tex, mvp, scissor_screen_px,
         display_pos_px, fb_scale, fb_size_px, first_instance, count,
         global_tint, accumulate_alpha);
}

void OverlayAtlasBatch::recordImGuiCallback(
    const GpuFrameContext &frame_ctx, Core::TextureHandle atlas_tex,
    const glm::mat4 &mvp, const glm::ivec4 &scissor_screen_px,
    const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
    const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
    const glm::vec4 &global_tint, bool accumulate_alpha) const {
  record(frame_ctx.commandBuffer(), frame_ctx.activeSwapchainRenderPass(),
         frame_ctx.swapchainFormat(), atlas_tex, mvp, scissor_screen_px,
         display_pos_px, fb_scale, fb_size_px, first_instance, count,
         global_tint, accumulate_alpha);
}

} // namespace MapEditor::Rendering
