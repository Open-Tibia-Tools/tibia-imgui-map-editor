#include "Rendering/Passes/FloorFadeCompositor.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include <SDL3/SDL_error.h>
#include <array>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

namespace {

struct alignas(16) FloorFadeUniforms {
  float alpha = 1.0f;
  float pad0[3] = {0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(FloorFadeUniforms) == 16,
              "FloorFadeUniforms must match 16B FS cbuffer");

} // namespace

bool FloorFadeCompositor::initialize(GpuDevice &device,
                                     GpuPipelineCache &pipelines) {
  shutdown();
  if (!device.isValid() || !pipelines.isInitialized()) {
    return false;
  }

  // Top-down SDL_GPU NDC quad: (-1, +1) maps to UV (0, 0), (+1, -1) to (1, 1).
  static constexpr std::array<float, 24> kQuad = {
      -1.0f,  1.0f, 0.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 0.0f,
       1.0f, -1.0f, 1.0f, 1.0f,
      -1.0f,  1.0f, 0.0f, 0.0f,
       1.0f, -1.0f, 1.0f, 1.0f,
      -1.0f, -1.0f, 0.0f, 1.0f,
  };

  SDL_GPUBufferCreateInfo vb_info{};
  vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  vb_info.size = static_cast<Uint32>(sizeof(kQuad));
  GpuBuffer vb(device.handle(),
               SDL_CreateGPUBuffer(device.handle(), &vb_info));
  if (!vb) {
    spdlog::error("FloorFadeCompositor: SDL_CreateGPUBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  if (!device.uploadBufferImmediate(vb.get(), kQuad.data(),
                                    static_cast<uint32_t>(sizeof(kQuad)))) {
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;
  layer_target_.setDevice(device.handle());
  layer_target_.setClearColorHint(0.0f, 0.0f, 0.0f, 0.0f);
  quad_vbo_ = std::move(vb);
  initialized_ = true;
  return true;
}

void FloorFadeCompositor::shutdown() noexcept {
  layer_target_.reset();
  layer_target_.setDevice(nullptr);
  quad_vbo_.reset();
  pipelines_ = nullptr;
  device_ = nullptr;
  initialized_ = false;
}

bool FloorFadeCompositor::ensureLayerTarget(int width, int height) {
  if (!initialized_ || width <= 0 || height <= 0) {
    return false;
  }
  return layer_target_.resize(width, height);
}

SDL_GPURenderPass *
FloorFadeCompositor::beginLayerRenderPass(SDL_GPUCommandBuffer *cmd, int width,
                                          int height) {
  if (cmd == nullptr || !ensureLayerTarget(width, height)) {
    return nullptr;
  }
  const SDL_GPUColorTargetInfo clear_ct =
      layer_target_.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 0.0f, true);
  return SDL_BeginGPURenderPass(cmd, &clear_ct, 1u, nullptr);
}

SDL_GPURenderPass *
FloorFadeCompositor::resumeLayerRenderPass(SDL_GPUCommandBuffer *cmd) {
  if (!initialized_ || cmd == nullptr || !layer_target_.isValid()) {
    return nullptr;
  }
  const SDL_GPUColorTargetInfo load_ct = layer_target_.makeLoadColorTargetInfo();
  return SDL_BeginGPURenderPass(cmd, &load_ct, 1u, nullptr);
}

void FloorFadeCompositor::compositeOntoCurrentTarget(
    SDL_GPUCommandBuffer *cmd, GpuRenderTarget &dest_target, float alpha) {
  if (!initialized_ || cmd == nullptr || !layer_target_.isValid() ||
      !dest_target.isValid()) {
    return;
  }
  const SDL_GPUColorTargetInfo load_ct = dest_target.makeLoadColorTargetInfo();
  SDL_GPURenderPass *render_pass =
      SDL_BeginGPURenderPass(cmd, &load_ct, 1u, nullptr);
  if (render_pass == nullptr) {
    spdlog::error("FloorFadeCompositor: SDL_BeginGPURenderPass failed: {}",
                  SDL_GetError());
    return;
  }
  recordComposite(cmd, render_pass, dest_target.format(), alpha);
  SDL_EndGPURenderPass(render_pass);
}

void FloorFadeCompositor::recordComposite(SDL_GPUCommandBuffer *cmd,
                                          SDL_GPURenderPass *render_pass,
                                          SDL_GPUTextureFormat target_format,
                                          float alpha) const {
  if (!initialized_ || cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      !layer_target_.isValid()) {
    return;
  }

  SDL_GPUGraphicsPipeline *pso =
      pipelines_->getOrCreate(PipelineId::FloorFade, target_format);
  if (pso == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  const FloorFadeUniforms fs_ubo{.alpha = alpha};
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));

  const SDL_GPUTextureSamplerBinding sampler_binding{
      .texture = layer_target_.texture(),
      .sampler = device_->nearestClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &sampler_binding, 1u);

  const SDL_GPUBufferBinding vb_binding{
      .buffer = quad_vbo_.get(),
      .offset = 0u,
  };
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, 6u, 1u, 0u, 0u);
}

} // namespace MapEditor::Rendering
