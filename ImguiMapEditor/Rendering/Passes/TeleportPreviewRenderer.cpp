#include "Rendering/Passes/TeleportPreviewRenderer.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include <algorithm>

namespace MapEditor::Rendering {

namespace {

constexpr int64_t kAnimQuantizeMs = 50;

} // namespace

TeleportPreviewRenderer::TeleportPreviewRenderer(
    GpuDevice &device, GpuPipelineCache &pipelines, GpuStagingRing &staging,
    SpriteBatch &sprite_batch, Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : device_(device), pipelines_(pipelines), staging_(staging),
      sprite_batch_(sprite_batch), sprite_manager_(sprite_manager),
      client_data_(client_data), game_target_(device.handle()),
      minimap_target_(device.handle()) {
  game_target_.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                                 Config::Rendering::VIEWPORT_CLEAR.g,
                                 Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  minimap_target_.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);
}

TeleportPreviewRenderer::~TeleportPreviewRenderer() = default;

Core::TeleportPreviewTexture TeleportPreviewRenderer::renderGamePreview(
    GpuFrameContext &frame_ctx, uint64_t session_id,
    const Domain::ChunkedMap &map, const Domain::Position &dest,
    const Services::ViewSettings &view_settings,
    const AnimationTicks &anim_ticks, int width_px, int height_px) {
  if (width_px <= 0 || height_px <= 0 || !device_.isValid() ||
      frame_ctx.commandBuffer() == nullptr) {
    return {};
  }

  const bool lighting_enabled = view_settings.map_lighting_enabled;
  const uint8_t server_intensity = static_cast<uint8_t>(
      std::clamp(view_settings.map_server_light_intensity, 0, 255));
  const uint8_t server_color = static_cast<uint8_t>(
      std::clamp(view_settings.map_server_light_color, 0, 215));
  const int client_ambient =
      std::clamp(view_settings.map_client_ambient_percent, 0, 100);
  const int64_t item_bucket =
      view_settings.animate_items ? (anim_ticks.global_ms / kAnimQuantizeMs) : 0;
  const int64_t creature_bucket =
      view_settings.animate_creatures
          ? (anim_ticks.creature_ms / kAnimQuantizeMs)
          : 0;

  const GameCacheKey key{
      .session_id = session_id,
      .map_ptr = &map,
      .client_data = client_data_,
      .map_rev = map.getRevision(),
      .dest = dest,
      .width_px = width_px,
      .height_px = height_px,
      .sprite_gen = sprite_manager_.getGeneration(),
      .cache_gen = sprite_manager_.getCacheGeneration(),
      .show_creatures = view_settings.show_creatures,
      .lighting_enabled = lighting_enabled,
      .server_light_intensity = server_intensity,
      .server_light_color = server_color,
      .client_ambient_percent = client_ambient,
      .item_anim_bucket = item_bucket,
      .creature_anim_bucket = creature_bucket,
  };

  if (game_cache_valid_ && !last_had_missing_sprites_ &&
      game_target_.isValid() && key == last_game_key_) {
    return cached_game_tex_;
  }

  if (!game_renderer_) {
    game_renderer_ = std::make_unique<IngamePreviewRenderer>(
        device_, pipelines_, staging_, sprite_batch_, sprite_manager_,
        client_data_);
  }
  if (!game_target_.resize(device_.handle(), width_px, height_px) ||
      !game_target_.isValid()) {
    game_cache_valid_ = false;
    return {};
  }

  Domain::GamePreviewState state{};
  state.locked_pos = Domain::Position{
      dest.x, dest.y,
      static_cast<int16_t>(std::clamp<int>(
          dest.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))};
  state.viewport = {Config::Preview::WIDTH_TILES, Config::Preview::HEIGHT_TILES};
  state.floor_fade.fade_duration_ms = 0;
  state.floor_fade.shadow_floor_intensity = 50;
  state.lighting_enabled = lighting_enabled;
  state.server_light = {server_intensity, server_color};
  state.client_ambient_percent = client_ambient;

  const FramebufferCrop crop = game_renderer_->renderGamePreviewToViewport(
      frame_ctx, game_target_, map, state, view_settings, width_px, height_px,
      anim_ticks, /*show_player=*/false);

  ++game_render_count_;
  last_had_missing_sprites_ = game_renderer_->hadMissingSprites();
  last_game_key_ = key;
  cached_game_tex_ = Core::TeleportPreviewTexture{
      .texture = Core::TextureHandle::fromPtr(game_target_.texture()),
      .width_px = width_px,
      .height_px = height_px,
      .uv0_x = crop.uv0_x,
      .uv0_y = crop.uv0_y,
      .uv1_x = crop.uv1_x,
      .uv1_y = crop.uv1_y,
  };
  game_cache_valid_ = true;
  return cached_game_tex_;
}

Core::TeleportPreviewTexture TeleportPreviewRenderer::renderMinimapPreview(
    GpuFrameContext &frame_ctx, uint64_t session_id,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    MinimapRenderer &minimap_renderer, const Domain::Position &dest,
    int zoom_step, bool show_all_floors,
    Core::FloorVisibilityMode floor_visibility_mode, int width_px,
    int height_px) {
  if (width_px <= 0 || height_px <= 0 || !device_.isValid() ||
      frame_ctx.commandBuffer() == nullptr) {
    return {};
  }

  const int clamped_zoom =
      std::clamp(zoom_step, 0, MinimapRenderer::NUM_ZOOM_STEPS - 1);
  const MinimapCacheKey key{
      .session_id = session_id,
      .map_ptr = &map,
      .client_data = client_data,
      .minimap_renderer = &minimap_renderer,
      .map_rev = map.getRevision(),
      .dest = dest,
      .zoom_step = clamped_zoom,
      .show_all_floors = show_all_floors,
      .floor_visibility_mode = floor_visibility_mode,
      .width_px = width_px,
      .height_px = height_px,
  };

  if (minimap_cache_valid_ && minimap_target_.isValid() &&
      key == last_minimap_key_) {
    return cached_minimap_tex_;
  }

  minimap_target_.setDevice(device_.handle());

  ChunkedMapMinimapSource source(&map, client_data);
  const MinimapRenderer::RenderViewParams params{
      .data_source = &source,
      .center_x = static_cast<double>(dest.x) + 0.5,
      .center_y = static_cast<double>(dest.y) + 0.5,
      .floor = static_cast<int16_t>(std::clamp<int>(
          dest.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR)),
      .zoom_step = clamped_zoom,
      .show_all_floors = show_all_floors,
      .floor_visibility_mode = floor_visibility_mode,
      .allow_dirty_refresh = true,
  };

  if (!minimap_renderer.renderViewTo(frame_ctx, minimap_target_, width_px,
                                     height_px, params) ||
      !minimap_target_.isValid()) {
    minimap_cache_valid_ = false;
    return {};
  }

  ++minimap_render_count_;
  last_minimap_key_ = key;
  cached_minimap_tex_ = Core::TeleportPreviewTexture{
      .texture = Core::TextureHandle::fromPtr(minimap_target_.texture()),
      .width_px = width_px,
      .height_px = height_px,
      .uv0_x = 0.0f,
      .uv0_y = 0.0f,
      .uv1_x = 1.0f,
      .uv1_y = 1.0f,
  };
  minimap_cache_valid_ = true;
  return cached_minimap_tex_;
}

void TeleportPreviewRenderer::invalidate() noexcept {
  game_cache_valid_ = false;
  minimap_cache_valid_ = false;
  last_had_missing_sprites_ = false;
}

void TeleportPreviewRenderer::invalidateForSession(
    uint64_t session_id) noexcept {
  if (game_cache_valid_ && last_game_key_.session_id == session_id) {
    game_cache_valid_ = false;
    last_had_missing_sprites_ = false;
  }
  if (minimap_cache_valid_ && last_minimap_key_.session_id == session_id) {
    minimap_cache_valid_ = false;
  }
}

void TeleportPreviewRenderer::releaseGpuResources() {
  game_renderer_.reset();
  game_target_.reset();
  minimap_target_.reset();
  cached_game_tex_ = {};
  cached_minimap_tex_ = {};
  invalidate();
}

} // namespace MapEditor::Rendering
