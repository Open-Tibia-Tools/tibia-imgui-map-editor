#pragma once

#include "Core/TextureHandle.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <filesystem>
#include <glm/glm.hpp>
#include <span>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;

/**
 * Pure SDL_GPU (ImGui-free) instanced sprite batch rendering directly from
 * a 2D texture array atlas using PipelineId::SpriteBatchPreserveDest /
 * PipelineId::SpriteBatchAccumulate.
 */
class OverlayAtlasBatch {
public:
  OverlayAtlasBatch() = default;
  ~OverlayAtlasBatch() { shutdown(); }

  OverlayAtlasBatch(const OverlayAtlasBatch &) = delete;
  OverlayAtlasBatch &operator=(const OverlayAtlasBatch &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                                GpuStagingRing *staging_ring = nullptr);
  void shutdown() noexcept;

  void setShaderDirectory(std::filesystem::path /*shader_directory*/) {}
  [[nodiscard]] bool ensureInitialized() const noexcept { return initialized_; }
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  [[nodiscard]] bool prepare(GpuFrameContext &frame_ctx,
                             std::span<const SpriteInstance> instances);
  [[nodiscard]] bool prepare(SDL_GPUCopyPass *copy_pass,
                             GpuStagingRing &staging,
                             std::span<const SpriteInstance> instances);
  [[nodiscard]] bool uploadImmediate(std::span<const SpriteInstance> instances);

  void clear() noexcept { instance_count_ = 0; }
  [[nodiscard]] size_t getInstanceCount() const noexcept {
    return instance_count_;
  }

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, SDL_GPUTexture *atlas_tex,
              const glm::mat4 &mvp, const glm::ivec4 &scissor_screen_px,
              const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
              const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
              const glm::vec4 &global_tint = glm::vec4(1.0f),
              bool accumulate_alpha = false) const;

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              Core::TextureHandle atlas_tex, const glm::mat4 &mvp,
              const glm::ivec4 &scissor_screen_px,
              const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
              const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
              const glm::vec4 &global_tint = glm::vec4(1.0f),
              bool accumulate_alpha = false) const;

  void recordImGuiCallback(
      const GpuFrameContext &frame_ctx, Core::TextureHandle atlas_tex,
      const glm::mat4 &mvp, const glm::ivec4 &scissor_screen_px,
      const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
      const glm::ivec2 &fb_size_px, size_t first_instance, size_t count,
      const glm::vec4 &global_tint = glm::vec4(1.0f),
      bool accumulate_alpha = false) const;

private:
  [[nodiscard]] bool ensureInstanceCapacity(size_t required_instances);

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuStagingRing *staging_ring_ = nullptr;
  GpuBuffer quad_vbo_;
  GpuBuffer ebo_;
  GpuBuffer instance_vbo_;
  size_t gpu_capacity_ = 0;
  size_t instance_count_ = 0;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
