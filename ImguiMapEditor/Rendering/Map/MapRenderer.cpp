#include "Rendering/Map/MapRenderer.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Passes/GhostFloorRenderer.h"
#include "Rendering/Passes/LightingPass.h"
#include "Rendering/Passes/TerrainPass.h"
#include "Rendering/Passes/WallOutlineRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/LightingPolicy.h"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

namespace {

class LightingPassAdapter final : public IRenderPass {
public:
  void prepare(SDL_GPUCopyPass *copy_pass,
               const RenderContext &context) override {
    active_ = false;
    lighting_.prepare(copy_pass, context);
    if (copy_pass != nullptr && context.staging_ring != nullptr &&
        context.view_settings && context.view_settings->map_lighting_enabled &&
        context.state.light_manager &&
        context.state.light_manager->isInitialized()) {
      const Domain::WorldLight server_light{
          static_cast<uint8_t>(std::clamp(
              context.view_settings->map_server_light_intensity, 0, 255)),
          static_cast<uint8_t>(std::clamp(
              context.view_settings->map_server_light_color, 0, 215)),
      };
      active_ = Services::computeEffectiveAmbient(
                    context.current_floor, server_light,
                    context.view_settings->map_client_ambient_percent)
                    .is_dark;
    }
  }

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const RenderContext &context) override {
    lighting_.record(cmd, render_pass, target_format, context);
    if (active_ && context.sprite_batch != nullptr) {
      context.sprite_batch->recordDrawStats(1u, 0u);
    }
  }

  void render(const RenderContext & /*context*/) override {}

private:
  LightingPass lighting_;
  bool active_ = false;
};

class WallOutlinePassAdapter final : public IRenderPass {
public:
  explicit WallOutlinePassAdapter(Services::ClientDataService *client_data)
      : wall_outline_(client_data) {}

  [[nodiscard]] bool initialize(GpuDevice &device,
                                GpuPipelineCache &pipelines) {
    return wall_outline_.initialize(device, pipelines);
  }

  void prepare(SDL_GPUCopyPass *copy_pass,
               const RenderContext &context) override {
    if (copy_pass != nullptr && context.staging_ring != nullptr) {
      wall_outline_.prepare(copy_pass, *context.staging_ring, context);
    }
  }

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const RenderContext &context) override {
    wall_outline_.record(cmd, render_pass, target_format, context.mvp_matrix);
    if (wall_outline_.wasDrawnThisFrame() && context.sprite_batch != nullptr) {
      context.sprite_batch->recordDrawStats(1u, 0u);
    }
  }

  void render(const RenderContext & /*context*/) override {}

private:
  WallOutlineRenderer wall_outline_;
};

} // namespace

MapRenderer::MapRenderer(Services::ClientDataService *client_data,
                         Services::SpriteManager *sprite_manager)
    : client_data_(client_data), sprite_manager_(sprite_manager) {}

MapRenderer::~MapRenderer() { releaseGpuResources(); }

bool MapRenderer::initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                             GpuStagingRing &staging) {
  releaseGpuResources();

  if (!sprite_manager_) {
    spdlog::error("Failed to initialize MapRenderer: SpriteManager is null");
    return false;
  }
  if (!device.isValid() || !pipelines.isInitialized() ||
      !staging.isInitialized()) {
    spdlog::error("Failed to initialize MapRenderer: invalid GPU context");
    return false;
  }

  gpu_device_ = &device;
  pipeline_cache_ = &pipelines;
  staging_ring_ = &staging;

  render_target_.setDevice(device.handle());
  render_target_.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                                   Config::Rendering::VIEWPORT_CLEAR.g,
                                   Config::Rendering::VIEWPORT_CLEAR.b,
                                   Config::Rendering::VIEWPORT_CLEAR.a);

  sprite_batch_ = std::make_unique<SpriteBatch>(shader_directory_);
  if (!sprite_batch_->initialize(device, pipelines, staging)) {
    spdlog::error("Failed to initialize sprite batch");
    releaseGpuResources();
    return false;
  }

  tile_renderer_ = std::make_unique<TileRenderer>(
      *sprite_batch_, *sprite_manager_, client_data_, view_settings_);
  tile_renderer_->setTechnicalItemRegistry(technical_items_);
  tile_renderer_->setRenderParityFlags(last_parity_flags_);

  render_pipeline_.clear();
  terrain_pass_ = nullptr;

  // 1. Terrain Pass (Main map terrain + per-floor spawn/town/waypoint overlays
  //    + inter-floor shade + overlay collection)
  auto terrain_pass = std::make_unique<TerrainPass>(
      *tile_renderer_, chunk_visibility_, *sprite_batch_, *sprite_manager_,
      frame_data_collector_);
  terrain_pass->setClassicSelectionShade(classic_selection_shade_);
  terrain_pass_ = terrain_pass.get();
  render_pipeline_.addPass(std::move(terrain_pass));

  // 2. Lighting Pass (multiplies terrain and per-floor overlays, matching RME)
  render_pipeline_.addPass(std::make_unique<LightingPassAdapter>());

  // 3. Ghost Floor Pass (un-darkened)
  render_pipeline_.addPass(std::make_unique<GhostFloorRenderer>(
      *tile_renderer_, *sprite_batch_, chunk_visibility_, *sprite_manager_));

  // 4. Wall Outline Pass (un-darkened overlay)
  auto wall_pass = std::make_unique<WallOutlinePassAdapter>(client_data_);
  if (!wall_pass->initialize(device, pipelines)) {
    spdlog::warn(
        "Failed to initialize wall outline renderer - overlays disabled");
  }
  render_pipeline_.addPass(std::move(wall_pass));

  // Pre-warm the animated tile_patch compute pipeline so the first animated
  // frame avoids a cold shader compilation hitch.
  if (pipelines.getOrCreateCompute(ComputeShaderId::TilePatch) == nullptr) {
    spdlog::warn(
        "MapRenderer: failed to pre-warm TilePatch compute pipeline");
  }

  spdlog::debug("MapRenderer initialized with {} passes",
                render_pipeline_.getPassCount());
  return true;
}

bool MapRenderer::initialize() {
  if (gpu_device_ != nullptr && pipeline_cache_ != nullptr &&
      staging_ring_ != nullptr) {
    return initialize(*gpu_device_, *pipeline_cache_, *staging_ring_);
  }
  spdlog::warn("MapRenderer::initialize() called without GPU context");
  return false;
}

void MapRenderer::releaseGpuResources() noexcept {
  render_target_.reset();
  render_pipeline_.clear();
  terrain_pass_ = nullptr;
  tile_renderer_.reset();
  if (sprite_batch_) {
    sprite_batch_->shutdown();
    sprite_batch_.reset();
  }
  gpu_device_ = nullptr;
  pipeline_cache_ = nullptr;
  staging_ring_ = nullptr;
}

void MapRenderer::setViewSettings(Services::ViewSettings *settings) {
  view_settings_ = settings;
  if (tile_renderer_) {
    tile_renderer_->setViewSettings(settings);
  }
}

void MapRenderer::setLODMode(bool enabled) {
  render_pipeline_.setLODMode(enabled);
}

void MapRenderer::syncViewSettings() {
  if (view_settings_) {
    camera_.setZoom(view_settings_->zoom);
    camera_.setFloor(view_settings_->current_floor);
    show_grid_ = view_settings_->show_grid;
  }
}

void MapRenderer::render(GpuFrameContext &frame_ctx,
                         const Domain::ChunkedMap &map, RenderState &state,
                         int viewport_width, int viewport_height,
                         const AnimationTicks &anim_ticks) {
  if (!isInitialized() || viewport_width < 1 || viewport_height < 1 ||
      frame_ctx.commandBuffer() == nullptr) {
    return;
  }

  const int phys_w = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(viewport_width) * fb_scale_x_)));
  const int phys_h = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(viewport_height) * fb_scale_y_)));

  render_target_.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                                   Config::Rendering::VIEWPORT_CLEAR.g,
                                   Config::Rendering::VIEWPORT_CLEAR.b,
                                   Config::Rendering::VIEWPORT_CLEAR.a);
  if (!render_target_.resize(gpu_device_->handle(), phys_w, phys_h,
                             static_cast<float>(viewport_width),
                             static_cast<float>(viewport_height))) {
    return;
  }

  renderToTarget(frame_ctx, render_target_, map, state, viewport_width,
                 viewport_height, anim_ticks);
}

void MapRenderer::renderToTarget(GpuFrameContext &frame_ctx,
                                 GpuRenderTarget &target,
                                 const Domain::ChunkedMap &map,
                                 RenderState &state, int viewport_width,
                                 int viewport_height,
                                 const AnimationTicks &anim_ticks) {
  if (!isInitialized() || viewport_width < 1 || viewport_height < 1 ||
      frame_ctx.commandBuffer() == nullptr || !target.isValid()) {
    return;
  }

  camera_.setViewport(viewport_width, viewport_height);
  syncViewSettings();

  (void)state.ensureGpuInitialized(*gpu_device_, *pipeline_cache_);

  last_parity_flags_ =
      Domain::resolveFormatRules(map.getFormatProfile(), client_version_,
                                 map.getVersion().items_major_version,
                                 map.getVersion().items_minor_version)
          .toRenderParityFlags();
  if (tile_renderer_) {
    tile_renderer_->setRenderParityFlags(last_parity_flags_);
  }

  VisibleBounds base_bounds = camera_.getVisibleBounds();

  frame_data_collector_.beginFrame();
  state.overlay_collector.clear();
  sprite_batch_->resetFrameStats();
  sprite_batch_->resetFrameSegments();

  RenderOverlayUniforms overlays{};
  if (view_settings_) {
    overlays.show_technical_items = view_settings_->show_technical_items;
    overlays.show_invalid_tiles =
        view_settings_->show_invalid_tiles || view_settings_->show_invalid_items;
    overlays.show_invalid_zones = view_settings_->show_invalid_zones;
    overlays.show_houses = view_settings_->show_houses;
    overlays.ext_house_shader = view_settings_->ext_house_shader;
    overlays.show_blocking = view_settings_->show_blocking;
    overlays.ext_pathing_shader = view_settings_->ext_pathing_shader;
    overlays.show_towns = view_settings_->show_towns;
    overlays.current_house_id = current_house_id_;
  }
  sprite_batch_->setOverlayUniforms(overlays);

  const glm::mat4 mvp = target.getProjection() * camera_.getViewMatrix();
  GpuStagingRing *effective_staging =
      frame_ctx.stagingRing() ? frame_ctx.stagingRing() : staging_ring_;

  RenderContext context{
      map,
      state,
      anim_ticks,
      camera_,
      viewport_width,
      viewport_height,
      sprite_batch_.get(),
      mvp,
      base_bounds,
      camera_.getFloor(),
      frame_data_collector_.getMissingSpriteBuffer(),
      view_settings_,
      gpu_device_,
      pipeline_cache_,
      effective_staging,
      &frame_ctx,
  };

  SDL_GPUCommandBuffer *cmd = frame_ctx.commandBuffer();

  // Phase 1: Single CopyPass for all pass buffers, sprite patches, and sprite segments
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  if (copy_pass == nullptr) {
    return;
  }
  {
    std::optional<Services::SpriteManager::ScopedCopyPass> copy_pass_guard;
    if (sprite_manager_ != nullptr) {
      copy_pass_guard.emplace(*sprite_manager_, copy_pass);
    }
    render_pipeline_.prepare(copy_pass, context);
  }
  if (state.chunk_cache.getPendingPatchCount() > 0u) {
    (void)state.chunk_cache.prepareSpriteIdPatches(copy_pass,
                                                   *effective_staging);
  }
  if (sprite_batch_->getSegmentCount() > 0u) {
    sprite_batch_->prepareAllSegments(copy_pass);
  }
  SDL_EndGPUCopyPass(copy_pass);

  // Phase 1b: Single batched compute scatter for animated tile sprite_id patches
  if (state.chunk_cache.hasPreparedSpriteIdPatches()) {
    state.chunk_cache.dispatchSpriteIdPatches(cmd, *pipeline_cache_);
  }

  // Phase 2: Single RenderPass targeting offscreen R8G8B8A8_UNORM color target
  const SDL_GPUColorTargetInfo color_target = target.makeClearColorTargetInfo(
      Config::Rendering::VIEWPORT_CLEAR.r, Config::Rendering::VIEWPORT_CLEAR.g,
      Config::Rendering::VIEWPORT_CLEAR.b, Config::Rendering::VIEWPORT_CLEAR.a,
      true);
  SDL_GPURenderPass *render_pass =
      SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  if (render_pass == nullptr) {
    return;
  }
  render_pipeline_.record(cmd, render_pass, target.format(), context);
  SDL_EndGPURenderPass(render_pass);

  frame_data_collector_.endFrame(sprite_manager_);

  last_draw_calls_ = sprite_batch_->getFrameDrawCallCount();
  last_sprite_count_ = sprite_batch_->getFrameSpriteCount();
  last_chunk_count_ =
      terrain_pass_ ? static_cast<int>(terrain_pass_->getLastChunkCount()) : 0;
}

void MapRenderer::setCameraPosition(float x, float y) {
  camera_.setPosition(x, y);
}

void MapRenderer::setZoom(float zoom) { camera_.setZoom(zoom); }

void MapRenderer::setFloor(int floor) { camera_.setFloor(floor); }

void MapRenderer::setSelectionProvider(const ISelectionDataProvider *provider) {
  if (tile_renderer_) {
    tile_renderer_->setSelectionProvider(provider);
  }
}

void MapRenderer::setClassicSelectionShade(bool enabled) noexcept {
  classic_selection_shade_ = enabled;
  if (terrain_pass_) {
    terrain_pass_->setClassicSelectionShade(enabled);
  }
}

void MapRenderer::setTileOverrideProvider(
    const Domain::ITileOverrideProvider *provider) {
  if (tile_renderer_) {
    tile_renderer_->setTileOverrideProvider(provider);
  }
}

void MapRenderer::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  technical_items_ = tech_items;
  if (tile_renderer_) {
    tile_renderer_->setTechnicalItemRegistry(tech_items);
  }
}

void MapRenderer::setShaderDirectory(std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
}

void MapRenderer::setFramebufferScale(float sx, float sy) noexcept {
  fb_scale_x_ = (sx > 0.0f && std::isfinite(sx)) ? sx : 1.0f;
  fb_scale_y_ = (sy > 0.0f && std::isfinite(sy)) ? sy : 1.0f;
}

} // namespace MapEditor::Rendering
