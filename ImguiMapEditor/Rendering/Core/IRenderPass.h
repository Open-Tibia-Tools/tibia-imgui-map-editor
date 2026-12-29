#pragma once

#include "Domain/ChunkedMap.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Camera/ViewCamera.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Visibility/VisibleBounds.h"
#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>
#include <vector>

namespace MapEditor {
namespace Services {
struct ViewSettings;
}

namespace Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class SpriteBatch;

/**
 * Context containing all necessary state for a render pass.
 */
struct RenderContext {
  const Domain::ChunkedMap &map;
  RenderState &state;
  const AnimationTicks &anim_ticks;
  const ViewCamera &camera;

  // Frame metrics
  int viewport_width;
  int viewport_height;

  // Shared resources
  SpriteBatch *sprite_batch;

  // Calculated for this frame
  glm::mat4 mvp_matrix;
  VisibleBounds visible_bounds;
  int current_floor;

  // Access to frame-local buffers
  std::vector<uint32_t> &missing_sprites_buffer;

  // View settings (optional, can be nullptr)
  const Services::ViewSettings *view_settings;

  // SDL_GPU resources (nullable for headless/CPU tests)
  GpuDevice *gpu_device = nullptr;
  GpuPipelineCache *pipeline_cache = nullptr;
  GpuStagingRing *staging_ring = nullptr;
  GpuFrameContext *frame_context = nullptr;
};

/**
 * Interface for a discrete rendering pass.
 * Supports two-phase SDL_GPU execution (prepare in CopyPass, record in RenderPass).
 */
class IRenderPass {
public:
  virtual ~IRenderPass() = default;

  /**
   * Phase 1: Upload buffers/textures and record GPU draw commands during CopyPass.
   */
  virtual void prepare(SDL_GPUCopyPass * /*copy_pass*/,
                       const RenderContext & /*context*/) {}

  /**
   * Phase 2: Bind pipelines/resources and issue draws inside RenderPass.
   */
  virtual void record(SDL_GPUCommandBuffer * /*cmd*/,
                      SDL_GPURenderPass * /*render_pass*/,
                      SDL_GPUTextureFormat /*target_format*/,
                      const RenderContext & /*context*/) {}

  /**
   * Legacy single-phase execution hook (no-op for two-phase SDL_GPU passes).
   */
  virtual void render(const RenderContext &context) = 0;

  /**
   * Set LOD mode to enable/disable simplified rendering.
   * Default implementation does nothing.
   */
  virtual void setLODMode(bool enabled) {}
};

} // namespace Rendering
} // namespace MapEditor
