#pragma once

#include "Core/Config.h"
#include "Core/TextureHandle.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Camera/ViewCamera.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/IRenderPass.h"
#include "Rendering/Core/RenderPipeline.h"
#include "Rendering/Frame/FrameDataCollector.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Services/ViewSettings.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>

namespace MapEditor {

namespace Domain {
class ITileOverrideProvider;
}

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class TerrainPass;
class ISelectionDataProvider;

/**
 * Renders a Tibia map with isometric-style tile display via two-phase SDL_GPU.
 */
class MapRenderer {
public:
  MapRenderer(Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager);
  ~MapRenderer();

  MapRenderer(const MapRenderer &) = delete;
  MapRenderer &operator=(const MapRenderer &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                                GpuStagingRing &staging);
  bool initialize();
  void releaseGpuResources() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept {
    return gpu_device_ != nullptr && pipeline_cache_ != nullptr &&
           staging_ring_ != nullptr && sprite_batch_ != nullptr &&
           sprite_batch_->isInitialized() && tile_renderer_ != nullptr;
  }

  void render(GpuFrameContext &frame_ctx, const Domain::ChunkedMap &map,
              RenderState &state, int viewport_width, int viewport_height,
              const AnimationTicks &anim_ticks);

  void renderToTarget(GpuFrameContext &frame_ctx, GpuRenderTarget &target,
                      const Domain::ChunkedMap &map, RenderState &state,
                      int viewport_width, int viewport_height,
                      const AnimationTicks &anim_ticks);

  // Camera control delegates
  void setCameraPosition(float x, float y);
  glm::vec2 getCameraPosition() const { return camera_.getPosition(); }
  void setZoom(float zoom);
  float getZoom() const { return camera_.getZoom(); }
  void setFloor(int floor);
  int getFloor() const { return camera_.getFloor(); }

  // Display options
  void setGridVisible(bool visible) { show_grid_ = visible; }
  bool isGridVisible() const { return show_grid_; }
  void setViewSettings(Services::ViewSettings *settings);
  void setLODMode(bool enabled);

  // Selection provider
  void setSelectionProvider(const ISelectionDataProvider *provider);
  void setClassicSelectionShade(bool enabled) noexcept;
  [[nodiscard]] bool isClassicSelectionShadeEnabled() const noexcept {
    return classic_selection_shade_;
  }
  void setTileOverrideProvider(const Domain::ITileOverrideProvider *provider);
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items);
  void setCurrentHouseId(uint32_t house_id) noexcept {
    current_house_id_ = house_id;
  }
  void setClientVersion(const Domain::ClientVersion *client) noexcept {
    client_version_ = client;
  }
  [[nodiscard]] const Domain::ClientVersion *getClientVersion() const noexcept {
    return client_version_;
  }
  [[nodiscard]] const Domain::RenderParityFlags &
  getRenderParityFlags() const noexcept {
    return last_parity_flags_;
  }
  void setShaderDirectory(std::filesystem::path shader_directory);

  void setFramebufferScale(float sx, float sy) noexcept;
  [[nodiscard]] float getFramebufferScaleX() const noexcept {
    return fb_scale_x_;
  }
  [[nodiscard]] float getFramebufferScaleY() const noexcept {
    return fb_scale_y_;
  }

  // Output & GPU resource accessors
  [[nodiscard]] Core::TextureHandle getTextureHandle() const noexcept {
    return Core::TextureHandle::fromPtr(getTexture());
  }
  [[nodiscard]] SDL_GPUTexture *getTexture() const noexcept {
    return render_target_.isValid() ? render_target_.texture() : nullptr;
  }
  [[nodiscard]] const GpuRenderTarget &getRenderTarget() const noexcept {
    return render_target_;
  }
  [[nodiscard]] GpuDevice *getGpuDevice() const noexcept {
    return gpu_device_;
  }
  [[nodiscard]] GpuPipelineCache *getPipelineCache() const noexcept {
    return pipeline_cache_;
  }
  [[nodiscard]] GpuStagingRing *getStagingRing() const noexcept {
    return staging_ring_;
  }

  const ViewCamera &getCamera() const { return camera_; }

  // Stats
  int getLastDrawCallCount() const { return last_draw_calls_; }
  int getLastSpriteCount() const { return last_sprite_count_; }
  int getLastChunkCount() const { return last_chunk_count_; }

  // Services Access
  Services::ClientDataService *getClientData() const { return client_data_; }
  Services::SpriteManager *getSpriteManager() const { return sprite_manager_; }

  OverlaySpriteCache *getOverlaySpriteCache() {
    return sprite_manager_ ? &sprite_manager_->getOverlaySpriteCache()
                           : nullptr;
  }

  TileRenderer &getTileRenderer() { return *tile_renderer_; }

  SpriteBatch *getSpriteBatch() { return sprite_batch_.get(); }
  const SpriteBatch *getSpriteBatch() const { return sprite_batch_.get(); }

private:
  void syncViewSettings();

  Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  const Domain::ClientVersion *client_version_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  uint32_t current_house_id_ = 0;
  std::filesystem::path shader_directory_;

  GpuDevice *gpu_device_ = nullptr;
  GpuPipelineCache *pipeline_cache_ = nullptr;
  GpuStagingRing *staging_ring_ = nullptr;

  GpuRenderTarget render_target_;
  std::unique_ptr<SpriteBatch> sprite_batch_;
  std::unique_ptr<TileRenderer> tile_renderer_;

  RenderPipeline render_pipeline_;
  TerrainPass *terrain_pass_ = nullptr;
  bool classic_selection_shade_ = true;

  ViewCamera camera_;
  bool show_grid_ = true;
  float fb_scale_x_ = 1.0f;
  float fb_scale_y_ = 1.0f;
  Domain::RenderParityFlags last_parity_flags_{};

  int last_draw_calls_ = 0;
  int last_sprite_count_ = 0;
  int last_chunk_count_ = 0;

  FrameDataCollector frame_data_collector_;
  ChunkVisibilityManager chunk_visibility_;

  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;
};

} // namespace Rendering
} // namespace MapEditor
