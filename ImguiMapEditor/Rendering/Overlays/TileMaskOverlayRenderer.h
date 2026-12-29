#pragma once

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Overlays/TileMaskGpuBuffer.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <glm/glm.hpp>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;

struct TileMaskDrawParams {
  glm::vec4 quad_screen_px{0.0f};      // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 display_pos_px{0.0f};      // ImGui draw_data->DisplayPos
  glm::vec2 display_size_px{1.0f};     // ImGui draw_data->DisplaySize
  glm::vec2 fb_scale{1.0f};            // ImGui draw_data->FramebufferScale
  glm::ivec2 fb_size_px{1, 1};         // framebuffer size in physical px
  glm::ivec4 scissor_screen_px{0};     // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 ref_tile_screen_px{0.0f};  // screen px of (page_min_chunk*32 + mask_origin_tile)
  glm::ivec2 page_min_chunk{0, 0};     // page table top-left chunk in mask coords
  glm::ivec2 page_grid_size{0, 0};     // page table dimensions in chunks
  glm::ivec2 mask_origin_tile{0, 0};   // world tile offset ({0,0} world-space; anchor rigid)
  glm::ivec4 map_bounds_tiles{0, 0, 0, 0}; // [min_x, min_y, max_x_excl, max_y_excl]
  uint32_t page_table_offset = 0;
  float zoom = 1.0f;
  glm::vec4 wash_color{0.0f};
  glm::vec4 hatch_color{0.0f};
  float hatch_period_world_px = 4.0f;
  float hatch_width_px = 1.0f;
  glm::vec4 halo_color{0.0f, 0.0f, 0.0f, 0.76f};
  glm::vec4 core_color{0.45f, 0.92f, 1.0f, 0.96f};
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  float outset_px = 0.0f;
  int max_search_radius = 8; // clamped [1, 8]
};

/**
 * Pure SDL_GPU (100% ImGui-free) unified renderer for Domain::ChunkTileMask
 * overlays (Hover Preview LOD, Active Stroke LOD, Committed Selection LOD,
 * Magic Wand / Bucket fallbacks, Classic LOD). Renders each active floor in
 * 1 quad draw call using a 2-level chunk bitmask page table + O(R) bitwise SDF.
 */
class TileMaskOverlayRenderer {
public:
  TileMaskOverlayRenderer() = default;
  ~TileMaskOverlayRenderer() { shutdown(); }

  TileMaskOverlayRenderer(const TileMaskOverlayRenderer &) = delete;
  TileMaskOverlayRenderer &operator=(const TileMaskOverlayRenderer &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;

  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void draw(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
            SDL_GPUTextureFormat target_format,
            const TileMaskGpuBuffer &gpu_buffer,
            const TileMaskDrawParams &params) const;

  void recordImGuiCallback(const GpuFrameContext &frame_ctx,
                           const TileMaskGpuBuffer &gpu_buffer,
                           const TileMaskDrawParams &params) const;

private:
  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuBuffer quad_vbo_;
  bool initialized_ = false;
};

} // namespace MapEditor::Rendering
