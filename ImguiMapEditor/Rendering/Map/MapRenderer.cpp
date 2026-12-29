#include "Rendering/Passes/GhostFloorRenderer.h"
#include "Rendering/Passes/LightingPass.h"
#include "Rendering/Passes/TerrainPass.h"
#include "Rendering/Passes/WallOutlineRenderer.h"

#include "Core/Config.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/ClientDataService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Rendering {

MapRenderer::MapRenderer(Services::ClientDataService *client_data,
                         Services::SpriteManager *sprite_manager)
    : client_data_(client_data), sprite_manager_(sprite_manager) {}

MapRenderer::~MapRenderer() = default;

bool MapRenderer::initialize() {
  if (!sprite_manager_) {
    spdlog::error("Failed to initialize MapRenderer: SpriteManager is null");
    return false;
  }

  // Create sprite batch
  sprite_batch_ = std::make_unique<SpriteBatch>(shader_directory_);
  if (!sprite_batch_->initialize()) {
    spdlog::error("Failed to initialize sprite batch");
    return false;
  }

  // Create shared services
  tile_renderer_ = std::make_unique<TileRenderer>(
      *sprite_batch_, *sprite_manager_, client_data_, view_settings_);
  tile_renderer_->setTechnicalItemRegistry(technical_items_);
  tile_renderer_->setRenderParityFlags(last_parity_flags_);

  // --- Initialize Rendering Pipeline ---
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
  render_pipeline_.addPass(std::make_unique<LightingPass>());

  // 3. Ghost Floor Pass (un-darkened)
  render_pipeline_.addPass(std::make_unique<GhostFloorRenderer>(
      *tile_renderer_, *sprite_batch_, chunk_visibility_, *sprite_manager_));

  // 4. Wall Outline Pass (un-darkened overlay)
  auto wall_pass =
      std::make_unique<WallOutlineRenderer>(client_data_, shader_directory_);
  if (!wall_pass->initialize()) {
    spdlog::warn(
        "Failed to initialize wall outline renderer - overlays disabled");
  }
  render_pipeline_.addPass(std::move(wall_pass));

  spdlog::debug("MapRenderer initialized with {} passes",
                render_pipeline_.getPassCount());
  return true;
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

void MapRenderer::render(const Domain::ChunkedMap &map, RenderState &state,
                         int viewport_width, int viewport_height,
                         const AnimationTicks &anim_ticks) {
  if (viewport_width < 1 || viewport_height < 1)
    return;

  // Setup frame
  if (!setupFrame(viewport_width, viewport_height)) {
    return;
  }

  // Resolve per-frame visual parity flags once from map format rules.
  last_parity_flags_ =
      Domain::resolveFormatRules(map.getFormatProfile(), client_version_,
                                 map.getVersion().items_major_version,
                                 map.getVersion().items_minor_version)
          .toRenderParityFlags();
  if (tile_renderer_) {
    tile_renderer_->setRenderParityFlags(last_parity_flags_);
  }

  // Calculate visible bounds and MVP
  VisibleBounds base_bounds = camera_.getVisibleBounds();

  // Begin frame - clear buffers
  frame_data_collector_.beginFrame();
  state.overlay_collector.clear();
  sprite_batch_->resetFrameStats();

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

  // Calculate MVP matrix
  const glm::mat4 &view_matrix = camera_.getViewMatrix();
  glm::mat4 mvp = render_target_.getProjection() * view_matrix;

  render_target_.enableBlending();

  // Note: SpriteBatch prepare/begin moved to TerrainPass or individual passes
  // as needed. TerrainPass handles its own batch begin/end.

  // Create Render Context
  RenderContext context{
      map,
      state,
      anim_ticks,
      camera_,
      viewport_width,
      viewport_height,
      sprite_batch_.get(),                            // Shared sprite batch
      mvp,                                            // MVP Matrix
      base_bounds,                                    // Visible bounds
      camera_.getFloor(),                             // Current floor
      frame_data_collector_.getMissingSpriteBuffer(), // Missing sprites buffer
      view_settings_};                                // View settings

  // Execute Pipeline
  render_pipeline_.render(context);

  // End frame and cleanup
  frame_data_collector_.endFrame(sprite_manager_);

  // Note: sprite_batch_->end() called by individual passes if they used it.

  last_draw_calls_ = sprite_batch_->getFrameDrawCallCount();
  render_target_.unbind();
}

// --- Helper method implementations ---

bool MapRenderer::setupFrame(int viewport_width, int viewport_height) {
  camera_.setViewport(viewport_width, viewport_height);
  syncViewSettings();

  const int phys_w = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(viewport_width) * fb_scale_x_)));
  const int phys_h = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(viewport_height) * fb_scale_y_)));
  if (!render_target_.resize(phys_w, phys_h,
                             static_cast<float>(viewport_width),
                             static_cast<float>(viewport_height))) {
    return false;
  }

  render_target_.beginPass(glm::vec4(Config::Rendering::VIEWPORT_CLEAR.r,
                                     Config::Rendering::VIEWPORT_CLEAR.g,
                                     Config::Rendering::VIEWPORT_CLEAR.b,
                                     Config::Rendering::VIEWPORT_CLEAR.a));
  return true;
}

// renderToExternalFBO, setters/getters follow...

void MapRenderer::setCameraPosition(float x, float y) {
  camera_.setPosition(x, y);
}

void MapRenderer::setZoom(float zoom) { camera_.setZoom(zoom); }

void MapRenderer::setFloor(int floor) { camera_.setFloor(floor); }

uint32_t MapRenderer::getTextureId() const {
  return render_target_.isValid() ? render_target_.getTextureId() : 0;
}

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
} // namespace Rendering
} // namespace MapEditor
