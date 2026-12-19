#include "Rendering/Passes/IngamePreviewRenderer.h"

#include "Core/Config.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/LightingPolicy.h"
#include <algorithm>
#include <cmath>
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {
namespace {

constexpr float kTileSizeF = Config::Rendering::TILE_SIZE;
constexpr int kSpriteOverflowPadTiles = 2;
constexpr int64_t kDefaultFadeDurationMs = 500;

constexpr const char *kFadeVert = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
out vec2 vUV;
void main() {
  gl_Position = vec4(aPos, 0.0, 1.0);
  vUV = aUV;
}
)";

constexpr const char *kFadeFrag = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uFloorTex;
uniform float uAlpha;
void main() {
  vec4 c = texture(uFloorTex, vUV);
  FragColor = vec4(c.rgb * uAlpha, c.a * uAlpha);
}
)";

} // namespace

Services::ViewSettings IngamePreviewRenderer::makeCleanPreviewSettings() noexcept {
  Services::ViewSettings s;
  s.show_grid = s.show_all_floors = s.ghost_items = false;
  s.ghost_higher_floors = s.ghost_lower_floors = s.show_shade = false;
  s.show_spawns = s.show_spawn_radius = s.show_blocking = false;
  s.show_special_tiles = s.always_show_zones = s.show_houses = false;
  s.highlight_items = s.highlight_locked_doors = s.show_invalid_items = false;
  s.show_tooltips = s.show_as_minimap = s.show_wall_outline = false;
  s.show_wall_hooks = s.show_waypoints = s.show_towns = false;
  s.show_creatures = s.animate_items = s.animate_creatures = true;
  s.zoom = 1.0f;
  return s;
}

IngamePreviewRenderer::IngamePreviewRenderer(
    SpriteBatch &sprite_batch, Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : sprite_batch_(sprite_batch), sprite_manager_(sprite_manager),
      client_data_(client_data), preview_clean_settings_(makeCleanPreviewSettings()),
      preview_emitter_(sprite_batch),
      preview_item_renderer_(preview_emitter_, sprite_manager, client_data),
      preview_ground_renderer_(preview_item_renderer_, client_data),
      preview_creature_renderer_(preview_emitter_, sprite_manager, client_data,
                                 &preview_item_renderer_),
      floor_calculator_(std::make_unique<FloorVisibilityCalculator>(client_data)),
      start_time_(std::chrono::steady_clock::now()) {
  missing_sprites_.reserve(Config::Performance::MISSING_SPRITES_RESERVE);
  border_items_.reserve(16);
  bottom_items_.reserve(16);
  common_items_.reserve(32);
  on_top_items_.reserve(16);
  diag_slots_.reserve(32);
  floor_lights_.reserve(64);
}

IngamePreviewRenderer::IngamePreviewRenderer(
    TileRenderer &, SpriteBatch &sprite_batch,
    Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : IngamePreviewRenderer(sprite_batch, sprite_manager, client_data) {}

FramebufferCrop IngamePreviewRenderer::computeGeometry(
    const Domain::ViewportConfig &vp, int widget_w, int widget_h,
    float walk_offset_x, float walk_offset_y) const noexcept {
  FramebufferCrop crop;
  const Domain::ViewportConfig clean = Domain::sanitizeViewportConfig(vp);
  int visible_w = clean.visible_width;
  const int visible_h = clean.visible_height;

  if (clean.aspect_mode == Domain::ViewportAspectMode::Widescreen &&
      widget_w > 0 && widget_h > 0) {
    const float raw_w = static_cast<float>(visible_h) *
                        (static_cast<float>(widget_w) / static_cast<float>(widget_h));
    const int nearest_odd = 2 * static_cast<int>(std::lround((raw_w - 1.0f) * 0.5f)) + 1;
    visible_w = std::clamp(nearest_odd, 3, 31);
  }

  const int draw_w = visible_w + 3;
  const int draw_h = visible_h + 3;
  const int tile_px = Config::Rendering::TILE_DIMENSION;
  const int fbo_w = draw_w * tile_px;
  const int fbo_h = draw_h * tile_px;
  crop.visible_w_tiles = visible_w;
  crop.visible_h_tiles = visible_h;
  crop.draw_w_tiles = draw_w;
  crop.draw_h_tiles = draw_h;
  crop.virtual_center_x = draw_w / 2 - 1;
  crop.virtual_center_y = draw_h / 2 - 1;
  crop.fbo_width_px = fbo_w;
  crop.fbo_height_px = fbo_h;

  const float src_visible_w = static_cast<float>(visible_w) * kTileSizeF;
  const float src_visible_h = static_cast<float>(visible_h) * kTileSizeF;
  const float base_src_x = std::clamp(
      kTileSizeF + walk_offset_x, 0.0f,
      std::max(0.0f, static_cast<float>(fbo_w) - src_visible_w));
  const float base_src_y = std::clamp(
      kTileSizeF + walk_offset_y, 0.0f,
      std::max(0.0f, static_cast<float>(fbo_h) - src_visible_h));

  float src_x = base_src_x, src_y = base_src_y;
  float src_w = src_visible_w, src_h = src_visible_h;
  if (clean.aspect_mode == Domain::ViewportAspectMode::FillCrop &&
      widget_w > 0 && widget_h > 0) {
    const float src_aspect = src_visible_w / src_visible_h;
    const float dst_aspect = static_cast<float>(widget_w) / static_cast<float>(widget_h);
    if (dst_aspect > src_aspect) {
      src_h = src_visible_w / dst_aspect;
      src_y = base_src_y + (src_visible_h - src_h) * 0.5f;
    } else {
      src_w = src_visible_h * dst_aspect;
      src_x = base_src_x + (src_visible_w - src_w) * 0.5f;
    }
  }

  crop.src_x_px = src_x;
  crop.src_y_px = src_y;
  crop.src_w_px = src_w;
  crop.src_h_px = src_h;
  const float inv_w = (fbo_w > 0) ? (1.0f / static_cast<float>(fbo_w)) : 0.0f;
  const float inv_h = (fbo_h > 0) ? (1.0f / static_cast<float>(fbo_h)) : 0.0f;
  crop.uv0_x = src_x * inv_w;
  crop.uv1_x = (src_x + src_w) * inv_w;
  crop.uv0_y = 1.0f - (src_y * inv_h);
  crop.uv1_y = 1.0f - ((src_y + src_h) * inv_h);
  return crop;
}

FramebufferCrop IngamePreviewRenderer::renderGamePreview(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player) {
  return renderInternal(map, state, view_settings, widget_w, widget_h,
                        anim_ticks, show_player, 0, 0, false);
}

FramebufferCrop IngamePreviewRenderer::renderGamePreviewToViewport(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player) {
  FramebufferCrop crop = renderInternal(map, state, view_settings, widget_w,
                                        widget_h, anim_ticks, show_player,
                                        widget_w, widget_h, true);
  crop.uv0_x = 0.0f;
  crop.uv0_y = 1.0f;
  crop.uv1_x = 1.0f;
  crop.uv1_y = 0.0f;
  return crop;
}

void IngamePreviewRenderer::render(const Domain::ChunkedMap &map,
                                   int viewport_width, int viewport_height,
                                   float camera_x, float camera_y, int floor,
                                   float zoom, Services::ViewSettings *view_settings) {
  if (viewport_width < 1 || viewport_height < 1) return;

  const float safe_zoom = std::max(0.1f, zoom);
  const int vis_w = static_cast<int>(std::lround(viewport_width / (kTileSizeF * safe_zoom)));
  const int vis_h = static_cast<int>(std::lround(viewport_height / (kTileSizeF * safe_zoom)));

  Domain::GamePreviewState state;
  state.control_mode = Domain::PreviewControlMode::FollowCursor;
  state.locked_pos = Domain::Position{
      static_cast<int32_t>(std::floor(camera_x)),
      static_cast<int32_t>(std::floor(camera_y)),
      static_cast<int16_t>(std::clamp(floor, 0, FloorConstants::MAX_Z))};
  state.viewport = Domain::sanitizeViewportConfig(
      {vis_w, vis_h, Domain::ViewportAspectMode::Classic});
  state.floor_fade = {Domain::FloorViewMode::Fade, static_cast<int>(kDefaultFadeDurationMs), 50};
  state.lighting_enabled = view_settings && view_settings->preview_lighting_enabled;
  state.server_light = {
      static_cast<uint8_t>(view_settings ? std::clamp(view_settings->preview_ambient_light, 0, 255) : 250),
      215};
  state.client_ambient_percent = 0;

  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start_time_).count();
  const Services::ViewSettings &settings_ref = view_settings ? *view_settings : preview_clean_settings_;
  const AnimationTicks anim_ticks = AnimationTicks::calculate(
      settings_ref.animate_items ? now_ms : 0,
      settings_ref.animate_creatures ? now_ms : 0);

  (void)renderInternal(map, state, settings_ref, viewport_width, viewport_height,
                       anim_ticks, false, viewport_width, viewport_height, true);
}

FramebufferCrop IngamePreviewRenderer::renderInternal(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player, int target_vp_w,
    int target_vp_h, bool crop_to_viewport) {
  const Domain::Position cam_pos = show_player ? state.player.pos : state.locked_pos;
  const float walk_off_x = show_player ? state.player.walk_offset_x : 0.0f;
  const float walk_off_y = show_player ? state.player.walk_offset_y : 0.0f;
  const FramebufferCrop crop =
      computeGeometry(state.viewport, widget_w, widget_h, walk_off_x, walk_off_y);
  if (crop.fbo_width_px < 1 || crop.fbo_height_px < 1) return crop;

  const int vp_w = crop_to_viewport ? target_vp_w : crop.fbo_width_px;
  const int vp_h = crop_to_viewport ? target_vp_h : crop.fbo_height_px;
  if (vp_w < 1 || vp_h < 1) return crop;

  GLint caller_fbo = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &caller_fbo);

  glViewport(0, 0, vp_w, vp_h);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(Config::Rendering::VIEWPORT_CLEAR.r, Config::Rendering::VIEWPORT_CLEAR.g,
               Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  const int cam_x = cam_pos.x, cam_y = cam_pos.y;
  const int cam_z = std::clamp(static_cast<int>(cam_pos.z), 0, FloorConstants::MAX_Z);
  const bool check_limits = (state.floor_fade.mode != Domain::FloorViewMode::Always);
  const int locked_floor = (state.floor_fade.mode == Domain::FloorViewMode::Locked) ? cam_z : -1;
  const int first_vis = floor_calculator_->calcFirstVisibleFloor(
      map, cam_x, cam_y, cam_z, check_limits, locked_floor);
  const int last_vis = floor_calculator_->calcLastVisibleFloor(cam_z, locked_floor);
  // Match OTClient v8 (mapview.cpp:595): underground unclipped floor stays within range.
  const int unclipped_first =
      (cam_z > FloorConstants::SEA_FLOOR)
          ? std::max(cam_z - FloorConstants::AWARE_UNDERGROUND_FLOOR_RANGE,
                     static_cast<int>(FloorConstants::UNDERGROUND_FLOOR))
          : 0;

  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start_time_).count();
  const FloorFadeUpdate fade = floor_fade_.update(
      state.floor_fade.mode, state.floor_fade.fade_duration_ms, first_vis,
      last_vis, cam_x, cam_y, cam_z, now_ms, unclipped_first);

  const Services::EffectiveAmbient effective = Services::computeEffectiveAmbient(
      cam_z, state.server_light, state.client_ambient_percent);
  const bool collect_lighting =
      state.lighting_enabled && effective.is_dark && ensureLightOverlayInitialized();
  if (collect_lighting) {
    preview_light_map_.beginFrame(crop.draw_w_tiles, crop.draw_h_tiles,
                                  Config::Rendering::TILE_DIMENSION,
                                  effective.intensity, effective.color);
  }

  const float ortho_l = crop_to_viewport ? crop.src_x_px : 0.0f;
  const float ortho_t = crop_to_viewport ? crop.src_y_px : 0.0f;
  const float ortho_r = crop_to_viewport ? (crop.src_x_px + crop.src_w_px) : static_cast<float>(crop.fbo_width_px);
  const float ortho_b = crop_to_viewport ? (crop.src_y_px + crop.src_h_px) : static_cast<float>(crop.fbo_height_px);
  const glm::mat4 mvp = glm::ortho(ortho_l, ortho_r, ortho_b, ortho_t, -1.0f, 1.0f);

  missing_sprites_.clear();
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  const Domain::Position walking_tile =
      show_player ? computeWalkingTile(state.player) : Domain::Position{};
  const int min_gx = -kSpriteOverflowPadTiles, min_gy = -kSpriteOverflowPadTiles;
  const int max_gx = crop.draw_w_tiles + kSpriteOverflowPadTiles - 1;
  const int max_gy = crop.draw_h_tiles + kSpriteOverflowPadTiles - 1;
  const AtlasRegion *white_pixel = sprite_manager_.getAtlasManager().getWhitePixel();

  for (int z = fade.render_start_z; z >= fade.render_end_z; --z) {
    const float floor_alpha = floor_fade_.getFloorAlpha(z);
    if (floor_alpha <= 0.0f) {
      if (z < fade.first_visible_floor) break;
      continue;
    }

    const bool transparent_mode = floor_fade_.isFloorTransparentMode(z);
    const bool fading_out = floor_fade_.isFloorFadingOut(z);
    const bool use_fade_fbo =
        !transparent_mode && floor_alpha < 0.99f &&
        floor_fade_fbo_.resize(vp_w, vp_h) && ensureFadeCompositorInitialized();

    // Underground floor shadow (OTClient v8 mapview.cpp:146-150 & Redux parity).
    if (white_pixel && cam_z >= FloorConstants::UNDERGROUND_FLOOR && z == cam_z &&
        state.floor_fade.shadow_floor_intensity > 0) {
      const float shadow_a =
          static_cast<float>(std::clamp(state.floor_fade.shadow_floor_intensity, 0, 100)) / 100.0f;
      sprite_batch_.begin(mvp);
      preview_emitter_.emit(ortho_l, ortho_t, ortho_r - ortho_l, ortho_b - ortho_t,
                            *white_pixel, 0.0f, 0.0f, 0.0f, shadow_a);
      sprite_batch_.end(sprite_manager_.getAtlasManager());
    }

    if (use_fade_fbo) {
      floor_fade_fbo_.bind();
      glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }

    sprite_batch_.begin(mvp);
    const FloorRenderContext fc{
        z, cam_x, cam_y, cam_z, min_gx, min_gy, max_gx, max_gy,
        min_gx + min_gy, max_gx + max_gy,
        use_fade_fbo ? 1.0f : floor_alpha,
        transparent_mode, fading_out, collect_lighting, show_player, walking_tile};
    renderFloorTiles(map, state, crop, fc, anim_ticks, view_settings.animate_creatures);
    sprite_batch_.end(sprite_manager_.getAtlasManager());

    if (use_fade_fbo) {
      glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(caller_fbo));
      glViewport(0, 0, vp_w, vp_h);
      compositeFadeTexture(floor_fade_fbo_.getTextureId(), floor_alpha);
    }

    if (collect_lighting) {
      for (const QueuedLight &ql : floor_lights_) {
        preview_light_map_.addLight(ql.px, ql.py, ql.intensity, ql.color);
      }
    }
  }

  if (!missing_sprites_.empty()) sprite_manager_.requestSpritesAsync(missing_sprites_);
  glDisable(GL_BLEND);

  if (collect_lighting) {
    preview_light_map_.resolvePixels();
    const float sx = crop_to_viewport ? crop.src_x_px : 0.0f;
    const float sy = crop_to_viewport ? crop.src_y_px : 0.0f;
    const float sw = crop_to_viewport ? crop.src_w_px : static_cast<float>(crop.fbo_width_px);
    const float sh = crop_to_viewport ? crop.src_h_px : static_cast<float>(crop.fbo_height_px);
    preview_light_map_.uploadAndRender(light_overlay_, sx, sy, sw, sh, vp_w, vp_h);
  }
  return crop;
}

bool IngamePreviewRenderer::ensureLightOverlayInitialized() {
  if (light_overlay_init_failed_) return false;
  if (!light_overlay_.initialize()) {
    light_overlay_init_failed_ = true;
    spdlog::warn("IngamePreviewRenderer: Failed to initialize LightOverlay");
    return false;
  }
  return true;
}

Domain::Position IngamePreviewRenderer::screenToTile(
    float norm_u, float norm_v, const Domain::Position &cam_pos,
    const FramebufferCrop &crop) const noexcept {
  const float fbo_x = crop.src_x_px + norm_u * crop.src_w_px;
  const float fbo_y = crop.src_y_px + norm_v * crop.src_h_px;
  return Domain::Position{
      cam_pos.x + static_cast<int32_t>(std::floor(fbo_x / kTileSizeF)) - crop.virtual_center_x,
      cam_pos.y + static_cast<int32_t>(std::floor(fbo_y / kTileSizeF)) - crop.virtual_center_y,
      cam_pos.z};
}

bool IngamePreviewRenderer::getPlayerHudAnchor(
    const Domain::PreviewPlayerState &player, const Domain::Position &cam_pos,
    const FramebufferCrop &crop, float widget_w, float widget_h, float &out_x,
    float &out_y, bool &out_covered, const Domain::ChunkedMap &map) const {
  out_x = out_y = 0.0f;
  out_covered = false;
  if (crop.src_w_px <= 0.0f || crop.src_h_px <= 0.0f || widget_w <= 0.0f || widget_h <= 0.0f) {
    return false;
  }
  const int z_shift = cam_pos.z - player.pos.z;
  const float base_px = static_cast<float>(crop.virtual_center_x + (player.pos.x - cam_pos.x) - z_shift) * kTileSizeF + player.walk_offset_x;
  const float base_py = static_cast<float>(crop.virtual_center_y + (player.pos.y - cam_pos.y) - z_shift) * kTileSizeF + player.walk_offset_y;
  float disp_x = 0.0f, disp_y = 0.0f;
  if (client_data_) {
    const IO::ClientItem *od = (player.outfit.lookMount > 0)
        ? client_data_->getOutfitData(player.outfit.lookMount) : nullptr;
    if (!od && player.outfit.lookType > 0) od = client_data_->getOutfitData(player.outfit.lookType);
    if (od && od->has_offset) {
      disp_x = static_cast<float>(od->offset_x);
      disp_y = static_cast<float>(od->offset_y);
    }
  }
  const float elev = std::clamp(player.current_elevation, 0.0f, Config::Rendering::MAX_TILE_ELEVATION);
  out_x = ((base_px - elev - disp_x + kTileSizeF * 0.5f - crop.src_x_px) / crop.src_w_px) * widget_w;
  out_y = ((base_py - elev - disp_y - crop.src_y_px) / crop.src_h_px) * widget_h;
  out_covered = floor_calculator_->isTileCovered(map, player.pos.x, player.pos.y, player.pos.z, floor_fade_.getCachedFirstVisibleFloor());
  return out_x >= -kTileSizeF && out_x <= widget_w + kTileSizeF && out_y >= -kTileSizeF && out_y <= widget_h + kTileSizeF;
}

bool IngamePreviewRenderer::ensureFadeCompositorInitialized() {
  if (fade_init_failed_) return false;
  if (fade_shader_ && fade_shader_->isValid() && fade_vao_.isValid()) return true;
  fade_shader_ = std::make_unique<Shader>(kFadeVert, kFadeFrag);
  if (!fade_shader_->isValid()) {
    spdlog::warn("IngamePreviewRenderer: fade shader failed: {}", fade_shader_->getError());
    fade_init_failed_ = true;
    return false;
  }
  constexpr float kQuad[] = {
      -1.0f, -1.0f, 0.0f, 0.0f,
       1.0f, -1.0f, 1.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 1.0f,
      -1.0f, -1.0f, 0.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 1.0f,
      -1.0f,  1.0f, 0.0f, 1.0f,
  };
  fade_vao_.create();
  fade_vbo_.create();
  glBindVertexArray(fade_vao_.get());
  glBindBuffer(GL_ARRAY_BUFFER, fade_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);
  return true;
}

void IngamePreviewRenderer::compositeFadeTexture(uint32_t texture_id, float alpha) {
  if (!fade_shader_ || !fade_shader_->isValid() || !fade_vao_.isValid() || texture_id == 0) return;
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  fade_shader_->use();
  fade_shader_->setFloat("uAlpha", alpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture_id);
  fade_shader_->setInt("uFloorTex", 0);
  glBindVertexArray(fade_vao_.get());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  fade_shader_->unbind();
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace MapEditor::Rendering
