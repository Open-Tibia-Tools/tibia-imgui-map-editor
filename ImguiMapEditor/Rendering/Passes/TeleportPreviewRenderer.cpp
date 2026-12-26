#include "Rendering/Passes/TeleportPreviewRenderer.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <glad/glad.h>

namespace MapEditor::Rendering {

namespace {

constexpr int64_t kAnimQuantizeMs = 50;

[[nodiscard]] bool isFramebufferApiLoaded() noexcept {
  return glad_glGenFramebuffers != nullptr &&
         glad_glBindFramebuffer != nullptr &&
         glad_glGetIntegerv != nullptr;
}

struct ScopedFboBindingGuard {
  GLint prev_draw_fbo = 0;
  GLint prev_read_fbo = 0;

  ScopedFboBindingGuard() noexcept {
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo);
  }
  ~ScopedFboBindingGuard() noexcept {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prev_draw_fbo));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prev_read_fbo));
  }

  ScopedFboBindingGuard(const ScopedFboBindingGuard &) = delete;
  ScopedFboBindingGuard &operator=(const ScopedFboBindingGuard &) = delete;
};

} // namespace

TeleportPreviewRenderer::TeleportPreviewRenderer(
    SpriteBatch &sprite_batch, Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : sprite_batch_(sprite_batch), sprite_manager_(sprite_manager),
      client_data_(client_data) {}

TeleportPreviewRenderer::~TeleportPreviewRenderer() = default;

Core::TeleportPreviewTexture TeleportPreviewRenderer::renderGamePreview(
    uint64_t session_id, const Domain::ChunkedMap &map,
    const Domain::Position &dest, const Services::ViewSettings &view_settings,
    const AnimationTicks &anim_ticks, int width_px, int height_px) {
  if (width_px <= 0 || height_px <= 0 || !isFramebufferApiLoaded()) {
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

  if (game_cache_valid_ && !last_had_missing_sprites_ && game_fbo_.isValid() &&
      key == last_game_key_) {
    return cached_game_tex_;
  }

  if (!game_renderer_) {
    game_renderer_ = std::make_unique<IngamePreviewRenderer>(
        sprite_batch_, sprite_manager_, client_data_);
  }
  if (!game_fbo_.resize(width_px, height_px) || !game_fbo_.isValid()) {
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

  FramebufferCrop crop{};
  {
    ScopedFboBindingGuard fbo_guard;
    game_fbo_.bind();
    crop = game_renderer_->renderGamePreviewToViewport(
        map, state, view_settings, width_px, height_px, anim_ticks,
        /*show_player=*/false);
  }

  ++game_render_count_;
  last_had_missing_sprites_ = game_renderer_->hadMissingSprites();
  last_game_key_ = key;
  cached_game_tex_ = Core::TeleportPreviewTexture{
      .texture_id = game_fbo_.getTextureId(),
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
    uint64_t session_id, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    MinimapRenderer &minimap_renderer, const Domain::Position &dest,
    int zoom_step, bool show_all_floors,
    Core::FloorVisibilityMode floor_visibility_mode, int width_px,
    int height_px) {
  if (width_px <= 0 || height_px <= 0 || !isFramebufferApiLoaded()) {
    return {};
  }

  const int clamped_zoom =
      std::clamp(zoom_step, 0, MinimapRenderer::NUM_ZOOM_STEPS - 1);
  const MinimapCacheKey key{
      .session_id = session_id,
      .map_ptr = &map,
      .client_data = client_data,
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

  if (!minimap_renderer.renderViewTo(minimap_target_, width_px, height_px,
                                     params) ||
      !minimap_target_.isValid()) {
    minimap_cache_valid_ = false;
    return {};
  }

  ++minimap_render_count_;
  last_minimap_key_ = key;
  cached_minimap_tex_ = Core::TeleportPreviewTexture{
      .texture_id = minimap_target_.getTextureId(),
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
  game_fbo_ = Framebuffer{};
  minimap_target_ = RenderTarget{};
  cached_game_tex_ = {};
  cached_minimap_tex_ = {};
  invalidate();
}

} // namespace MapEditor::Rendering
