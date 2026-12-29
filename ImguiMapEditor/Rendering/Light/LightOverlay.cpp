#include "Rendering/Light/LightOverlay.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include <SDL3/SDL_error.h>
#include <array>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

struct alignas(16) LightOverlayFragUniforms {
  glm::vec2 uv_scale{1.0f, 1.0f};
  glm::vec2 uv_min{0.0f, 0.0f};
  glm::vec2 uv_max{1.0f, 1.0f};
  glm::vec2 pad0{0.0f, 0.0f};
};
static_assert(sizeof(LightOverlayFragUniforms) == 32);

constexpr std::array<float, 24> kUnitQuadVertices = {
    0.0f, 0.0f, 0.0f, 0.0f,
    1.0f, 0.0f, 1.0f, 0.0f,
    1.0f, 1.0f, 1.0f, 1.0f,
    0.0f, 0.0f, 0.0f, 0.0f,
    1.0f, 1.0f, 1.0f, 1.0f,
    0.0f, 1.0f, 0.0f, 1.0f,
};

} // namespace

bool LightOverlay::initialize(GpuDevice &device, GpuPipelineCache &pipelines) {
  if (initialized_ && device_ == &device && pipelines_ == &pipelines) {
    return true;
  }
  shutdown();

  if (!device.isValid() || !pipelines.isInitialized()) {
    spdlog::error("LightOverlay::initialize: invalid GpuDevice or "
                  "GpuPipelineCache");
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;

  if (!createQuad()) {
    spdlog::error("LightOverlay: Failed to create unit quad buffer");
    shutdown();
    return false;
  }

  initialized_ = true;
  return true;
}

void LightOverlay::shutdown() noexcept {
  quad_buffer_.reset();
  device_ = nullptr;
  pipelines_ = nullptr;
  initialized_ = false;
}

bool LightOverlay::createQuad() {
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }

  constexpr uint32_t kBufferBytes =
      static_cast<uint32_t>(sizeof(kUnitQuadVertices));
  SDL_GPUBufferCreateInfo buf_info{};
  buf_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  buf_info.size = kBufferBytes;

  quad_buffer_.reset(device_->handle(),
                     SDL_CreateGPUBuffer(device_->handle(), &buf_info));
  if (!quad_buffer_) {
    spdlog::error("LightOverlay: SDL_CreateGPUBuffer failed: {}",
                  SDL_GetError());
    return false;
  }

  if (!device_->uploadBufferImmediate(quad_buffer_.get(),
                                      kUnitQuadVertices.data(), kBufferBytes,
                                      0u)) {
    spdlog::error("LightOverlay: Failed to upload static unit quad");
    quad_buffer_.reset();
    return false;
  }

  return true;
}

void LightOverlay::apply(SDL_GPUCommandBuffer *cmd,
                         SDL_GPURenderPass *render_pass,
                         SDL_GPUTexture *light_tex,
                         SDL_GPUTextureFormat target_format,
                         const glm::vec4 &dest_rect,
                         const glm::vec2 &viewport_size,
                         const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                         const glm::vec2 &uv_max) const {
  if (viewport_size.x <= 0.0f || viewport_size.y <= 0.0f ||
      dest_rect.z <= 0.0f || dest_rect.w <= 0.0f) {
    return;
  }

  const glm::mat4 projection = glm::ortho(
      0.0f, viewport_size.x, viewport_size.y, 0.0f, -1.0f, 1.0f);
  glm::mat4 model(1.0f);
  model = glm::translate(model, glm::vec3(dest_rect.x, dest_rect.y, 0.0f));
  model = glm::scale(model, glm::vec3(dest_rect.z, dest_rect.w, 1.0f));
  applyWithMvp(cmd, render_pass, light_tex, target_format, projection * model,
               uv_scale, uv_min, uv_max);
}

void LightOverlay::apply(const GpuFrameContext &frame_ctx,
                         SDL_GPURenderPass *render_pass,
                         SDL_GPUTexture *light_tex,
                         SDL_GPUTextureFormat target_format,
                         const glm::vec4 &dest_rect,
                         const glm::vec2 &viewport_size,
                         const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                         const glm::vec2 &uv_max) const {
  apply(frame_ctx.commandBuffer(), render_pass, light_tex, target_format,
        dest_rect, viewport_size, uv_scale, uv_min, uv_max);
}

void LightOverlay::applyNdc(SDL_GPUCommandBuffer *cmd,
                            SDL_GPURenderPass *render_pass,
                            SDL_GPUTexture *light_tex,
                            SDL_GPUTextureFormat target_format,
                            const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                            const glm::vec2 &uv_max) const {
  const glm::mat4 mvp = glm::ortho(0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f);
  applyWithMvp(cmd, render_pass, light_tex, target_format, mvp, uv_scale,
               uv_min, uv_max);
}

void LightOverlay::applyNdc(const GpuFrameContext &frame_ctx,
                            SDL_GPURenderPass *render_pass,
                            SDL_GPUTexture *light_tex,
                            SDL_GPUTextureFormat target_format,
                            const glm::vec2 &uv_scale, const glm::vec2 &uv_min,
                            const glm::vec2 &uv_max) const {
  applyNdc(frame_ctx.commandBuffer(), render_pass, light_tex, target_format,
           uv_scale, uv_min, uv_max);
}

void LightOverlay::applyWithMvp(SDL_GPUCommandBuffer *cmd,
                                SDL_GPURenderPass *render_pass,
                                SDL_GPUTexture *light_tex,
                                SDL_GPUTextureFormat target_format,
                                const glm::mat4 &mvp,
                                const glm::vec2 &uv_scale,
                                const glm::vec2 &uv_min,
                                const glm::vec2 &uv_max) const {
  if (!initialized_ || device_ == nullptr || pipelines_ == nullptr ||
      cmd == nullptr || render_pass == nullptr || light_tex == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      !quad_buffer_.isValid()) {
    return;
  }

  SDL_GPUGraphicsPipeline *pso =
      pipelines_->getOrCreate(PipelineId::LightOverlayMultiply, target_format);
  SDL_GPUSampler *sampler = device_->linearClamp();
  if (pso == nullptr || sampler == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);
  SDL_PushGPUVertexUniformData(cmd, 0u, &mvp, sizeof(mvp));

  const LightOverlayFragUniforms frag_uniforms{
      .uv_scale = uv_scale,
      .uv_min = uv_min,
      .uv_max = uv_max,
      .pad0 = {0.0f, 0.0f},
  };
  SDL_PushGPUFragmentUniformData(cmd, 0u, &frag_uniforms,
                                 sizeof(frag_uniforms));

  const SDL_GPUTextureSamplerBinding tex_binding{light_tex, sampler};
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &tex_binding, 1u);

  const SDL_GPUBufferBinding vb_binding{quad_buffer_.get(), 0u};
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, 6u, 1u, 0u, 0u);
}

void LightOverlay::applyWithMvp(const GpuFrameContext &frame_ctx,
                                SDL_GPURenderPass *render_pass,
                                SDL_GPUTexture *light_tex,
                                SDL_GPUTextureFormat target_format,
                                const glm::mat4 &mvp,
                                const glm::vec2 &uv_scale,
                                const glm::vec2 &uv_min,
                                const glm::vec2 &uv_max) const {
  applyWithMvp(frame_ctx.commandBuffer(), render_pass, light_tex, target_format,
               mvp, uv_scale, uv_min, uv_max);
}

} // namespace MapEditor::Rendering
