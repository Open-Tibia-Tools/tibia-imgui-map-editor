#pragma once

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;

struct SilhouetteDrawParams {
  glm::vec4 quad_screen_px{0.0f};      // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 display_pos_px{0.0f};      // ImGui draw_data->DisplayPos
  glm::vec2 display_size_px{1.0f};     // ImGui draw_data->DisplaySize
  glm::vec2 fb_scale{1.0f};            // ImGui draw_data->FramebufferScale
  glm::ivec2 fb_size_px{1, 1};         // framebuffer size in physical px
  glm::ivec4 scissor_screen_px{0};     // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 mask_origin_screen_px{0.0f};
  glm::vec2 mask_world_min_px{0.0f};
  float zoom = 1.0f;
  float step_world_px = 1.0f;
  glm::vec4 wash_color{0.0f};
  glm::vec4 hatch_color{0.0f};
  float hatch_period_world_px = 4.0f;
  float hatch_width_px = 1.0f;
  glm::vec4 halo_color{0.0f, 0.0f, 0.0f, 0.76f};
  glm::vec4 core_color{0.45f, 0.92f, 1.0f, 0.96f};
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  int max_search_radius = 4; // clamped [1, 8]; default 4 preserves Magic Wand/Bucket cost
};

/**
 * Pure SDL_GPU (ImGui-free) shared pipeline for packed R8_UNORM sprite
 * silhouettes. Owns a static unit-quad GpuBuffer (2 floats/vertex) and borrows
 * GpuDevice + GpuPipelineCache; renders any caller-owned SilhouetteMaskTexture
 * in 1 quad draw call (wash + analytic world-locked 45-deg hatch + halo + core).
 */
class SilhouetteOverlayRenderer {
public:
  SilhouetteOverlayRenderer() = default;
  ~SilhouetteOverlayRenderer() { shutdown(); }

  SilhouetteOverlayRenderer(const SilhouetteOverlayRenderer &) = delete;
  SilhouetteOverlayRenderer &
  operator=(const SilhouetteOverlayRenderer &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;

  void setShaderDirectory(std::filesystem::path /*shader_directory*/) {}
  [[nodiscard]] bool ensureInitialized() const noexcept { return initialized_; }
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void draw(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
            SDL_GPUTextureFormat target_format,
            const SilhouetteMaskTexture &mask_tex,
            const SilhouetteDrawParams &params) const;

  void draw(SDL_GPURenderPass *render_pass, SDL_GPUTextureFormat target_format,
            const SilhouetteMaskTexture &mask_tex,
            const SilhouetteDrawParams &params,
            SDL_GPUCommandBuffer *cmd = nullptr) const;

  void drawFromImGuiCallback(const SilhouetteMaskTexture &mask_tex,
                             const SilhouetteDrawParams &params,
                             SDL_GPUTextureFormat target_format,
                             SDL_GPURenderPass *render_pass,
                             SDL_GPUCommandBuffer *cmd) const;

  void recordImGuiCallback(const GpuFrameContext &frame_ctx,
                           const SilhouetteMaskTexture &mask_tex,
                           const SilhouetteDrawParams &params) const;

private:
  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuBuffer quad_vbo_;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
