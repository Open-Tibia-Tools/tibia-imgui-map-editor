#include "Rendering/Passes/IngamePreviewRenderer.h"

#include "Core/Config.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/CreatureHudMetadata.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include "Services/LightingPolicy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {
namespace {

constexpr float kTileSizeF = Config::Rendering::TILE_SIZE;
constexpr int kSpriteOverflowPadTiles = 2;
constexpr int64_t kDefaultFadeDurationMs = 500;

} // namespace

Services::ViewSettings IngamePreviewRenderer::makeCleanPreviewSettings() noexcept {
  Services::ViewSettings s;
  s.show_grid = s.show_all_floors = s.ghost_items = false;
  s.ghost_higher_floors = s.ghost_lower_floors = s.show_shade = false;
  s.show_spawns = s.show_spawn_radius = s.show_blocking = false;
  s.show_special_tiles = s.always_show_zones = s.show_houses = false;
  s.show_missing_ground = false;
  s.highlight_items = s.highlight_locked_doors = s.show_invalid_items = false;
  s.show_tooltips = s.show_as_minimap = s.show_wall_outline = false;
  s.show_wall_hooks = s.show_waypoints = s.show_towns = false;
  s.show_creatures = s.animate_items = s.animate_creatures = true;
  s.show_creature_names = true;
  s.show_creature_timers = false;
  s.zoom = 1.0f;
  return s;
}

IngamePreviewRenderer::IngamePreviewRenderer(
    SpriteBatch &sprite_batch, Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : sprite_batch_(sprite_batch), sprite_manager_(sprite_manager),
      floor_calculator_(client_data),
      tile_pass_(sprite_batch, sprite_manager, client_data, floor_calculator_,
                 makeCleanPreviewSettings()),
      start_time_(std::chrono::steady_clock::now()) {}

IngamePreviewRenderer::IngamePreviewRenderer(
    TileRenderer &, SpriteBatch &sprite_batch,
    Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data)
    : IngamePreviewRenderer(sprite_batch, sprite_manager, client_data) {}

FramebufferCrop IngamePreviewRenderer::computeFramebufferCrop(
    const Domain::ViewportConfig &vp, float walk_offset_x,
    float walk_offset_y) noexcept {
  FramebufferCrop crop;
  const Domain::ViewportConfig clean = Domain::sanitizeViewportConfig(vp);
  const int visible_w = clean.visible_width;
  const int visible_h = clean.visible_height;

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
  const float src_x = std::clamp(
      kTileSizeF + walk_offset_x, 0.0f,
      std::max(0.0f, static_cast<float>(fbo_w) - src_visible_w));
  const float src_y = std::clamp(
      kTileSizeF + walk_offset_y, 0.0f,
      std::max(0.0f, static_cast<float>(fbo_h) - src_visible_h));

  crop.src_x_px = src_x;
  crop.src_y_px = src_y;
  crop.src_w_px = src_visible_w;
  crop.src_h_px = src_visible_h;
  const float inv_w = (fbo_w > 0) ? (1.0f / static_cast<float>(fbo_w)) : 0.0f;
  const float inv_h = (fbo_h > 0) ? (1.0f / static_cast<float>(fbo_h)) : 0.0f;
  crop.uv0_x = src_x * inv_w;
  crop.uv1_x = (src_x + src_visible_w) * inv_w;
  crop.uv0_y = 1.0f - (src_y * inv_h);
  crop.uv1_y = 1.0f - ((src_y + src_visible_h) * inv_h);
  return crop;
}

FramebufferCrop IngamePreviewRenderer::computeGeometry(
    const Domain::ViewportConfig &vp, int /*widget_w*/, int /*widget_h*/,
    float walk_offset_x, float walk_offset_y) const noexcept {
  return computeFramebufferCrop(vp, walk_offset_x, walk_offset_y);
}

FramebufferCrop IngamePreviewRenderer::renderGamePreview(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player,
    std::optional<int64_t> now_ms_override) {
  return renderInternal(map, state, view_settings, widget_w, widget_h,
                        anim_ticks, show_player, 0, 0, false, now_ms_override);
}

FramebufferCrop IngamePreviewRenderer::renderGamePreviewToViewport(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player,
    std::optional<int64_t> now_ms_override) {
  FramebufferCrop crop = renderInternal(map, state, view_settings, widget_w,
                                        widget_h, anim_ticks, show_player,
                                        widget_w, widget_h, true, now_ms_override);
  crop.uv0_x = 0.0f;
  crop.uv0_y = 1.0f;
  crop.uv1_x = 1.0f;
  crop.uv1_y = 0.0f;
  return crop;
}

FramebufferCrop IngamePreviewRenderer::renderGamePreviewToOwnedTarget(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player,
    std::optional<int64_t> now_ms_override,
    float fb_scale_x, float fb_scale_y) {
  if (widget_w < 1 || widget_h < 1) {
    return computeGeometry(state.viewport, widget_w, widget_h,
                           show_player ? state.player.walk_offset_x : 0.0f,
                           show_player ? state.player.walk_offset_y : 0.0f);
  }
  const float sx =
      (fb_scale_x > 0.0f && std::isfinite(fb_scale_x)) ? fb_scale_x : 1.0f;
  const float sy =
      (fb_scale_y > 0.0f && std::isfinite(fb_scale_y)) ? fb_scale_y : 1.0f;
  const int phys_w = std::max(
      1, static_cast<int>(std::lround(static_cast<double>(widget_w) * sx)));
  const int phys_h = std::max(
      1, static_cast<int>(std::lround(static_cast<double>(widget_h) * sy)));

  if (!owned_fbo_) {
    owned_fbo_ = std::make_unique<Framebuffer>();
  }
  if (!owned_fbo_->resize(phys_w, phys_h) || !owned_fbo_->isValid()) {
    spdlog::error(
        "IngamePreviewRenderer: Failed to resize owned framebuffer to {}x{}",
        phys_w, phys_h);
    return {};
  }

  std::array<GLint, 4> prev_viewport = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, prev_viewport.data());
  owned_fbo_->bind();
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  const FramebufferCrop crop = renderGamePreviewToViewport(
      map, state, view_settings, phys_w, phys_h, anim_ticks, show_player,
      now_ms_override);
  owned_fbo_->unbind();
  glViewport(prev_viewport[0], prev_viewport[1], prev_viewport[2],
             prev_viewport[3]);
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
  state.locked_pos = Domain::Position{
      static_cast<int32_t>(std::floor(camera_x)),
      static_cast<int32_t>(std::floor(camera_y)),
      static_cast<int16_t>(std::clamp(floor, 0, FloorConstants::MAX_Z))};
  state.viewport = Domain::sanitizeViewportConfig({vis_w, vis_h});
  state.floor_fade = {static_cast<int>(kDefaultFadeDurationMs), 50};
  state.lighting_enabled = view_settings && view_settings->preview_lighting_enabled;
  state.server_light = {
      static_cast<uint8_t>(view_settings ? std::clamp(view_settings->preview_ambient_light, 0, 255) : 250),
      215};
  state.client_ambient_percent = 0;

  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start_time_).count();
  const Services::ViewSettings &settings_ref =
      view_settings ? *view_settings : tile_pass_.getCleanSettings();
  const AnimationTicks anim_ticks = AnimationTicks::calculate(
      settings_ref.animate_items ? now_ms : 0,
      settings_ref.animate_creatures ? now_ms : 0);

  (void)renderInternal(map, state, settings_ref, viewport_width, viewport_height,
                       anim_ticks, false, viewport_width, viewport_height, true,
                       std::nullopt);
}

void IngamePreviewRenderer::applyCurrentLightMap(const FrameRenderParams &fp) {
  preview_light_map_.resolvePixels();
  preview_light_map_.uploadAndRender(light_overlay_, fp.ortho_l, fp.ortho_t,
                                     fp.ortho_r - fp.ortho_l,
                                     fp.ortho_b - fp.ortho_t, fp.vp_w, fp.vp_h);
}

void IngamePreviewRenderer::drawUndergroundShadow(const FrameRenderParams &fp,
                                                  int shadow_intensity_percent) {
  if (shadow_intensity_percent <= 0) return;
  const AtlasRegion *white_pixel = sprite_manager_.getAtlasManager().getWhitePixel();
  if (!white_pixel) return;
  const float shadow_a =
      static_cast<float>(std::clamp(shadow_intensity_percent, 0, 100)) / 100.0f;
  sprite_batch_.begin(fp.mvp);
  sprite_batch_.draw(fp.ortho_l, fp.ortho_t, fp.ortho_r - fp.ortho_l,
                     fp.ortho_b - fp.ortho_t, *white_pixel, 0.0f, 0.0f, 0.0f,
                     shadow_a);
  sprite_batch_.end(sprite_manager_.getAtlasManager());
}

void IngamePreviewRenderer::commitFloorLighting() {
  for (const IngamePreviewTilePass::ShadeReset &sr : tile_pass_.getFloorShadeResets()) {
    preview_light_map_.resetShade(sr.gx, sr.gy);
  }
  for (const IngamePreviewTilePass::QueuedLight &ql : tile_pass_.getFloorLights()) {
    preview_light_map_.addLight(ql.px, ql.py, ql.intensity, ql.color);
  }
}

void IngamePreviewRenderer::renderFloorLayer(
    int z, float floor_alpha, bool fading_out, const Domain::ChunkedMap &map,
    const Domain::GamePreviewState &state, const FramebufferCrop &crop,
    const FrameRenderParams &fp, const AnimationTicks &anim_ticks,
    bool &base_lit_applied) {
  // Underground floor shadow (OTClient v8 mapview.cpp:146-150 & Redux parity).
  if (fp.cam_z >= FloorConstants::UNDERGROUND_FLOOR && z == fp.cam_z) {
    drawUndergroundShadow(fp, state.floor_fade.shadow_floor_intensity);
  }

  // Use the exact same threshold as IngameFloorFade::isFloorFadingOut so no
  // [0.99, 1.0) gap can skip shading on high-refresh-rate frame 1.
  const bool needs_fade_fbo =
      (floor_alpha < IngameFloorFade::OPAQUE_THRESHOLD) || base_lit_applied;
  const bool use_fade_fbo =
      needs_fade_fbo && fade_compositor_.beginLayer(fp.vp_w, fp.vp_h);

  sprite_batch_.begin(fp.mvp, use_fade_fbo ? AlphaBlendMode::Accumulate
                                           : AlphaBlendMode::PreserveDest);
  const IngamePreviewTilePass::FloorPassParams pass_params{
      .z = z,
      .cam_x = fp.cam_x,
      .cam_y = fp.cam_y,
      .cam_z = fp.cam_z,
      .virtual_center_x = crop.virtual_center_x,
      .virtual_center_y = crop.virtual_center_y,
      .min_gx = fp.min_gx,
      .min_gy = fp.min_gy,
      .max_gx = fp.max_gx,
      .max_gy = fp.max_gy,
      .draw_alpha = use_fade_fbo ? 1.0f : floor_alpha,
      .collect_lighting = fp.collect_lighting,
      .show_creatures = fp.show_creatures,
      .animate_creatures = fp.anim_creatures,
      .show_player = fp.show_player,
      .walking_tile = fp.walking_tile,
  };
  tile_pass_.renderFloor(map, state, pass_params, anim_ticks);
  sprite_batch_.end(sprite_manager_.getAtlasManager());
  const bool has_floor_sprites = (sprite_batch_.getSpriteCount() > 0);

  const bool has_light_changes =
      !tile_pass_.getFloorShadeResets().empty() || !tile_pass_.getFloorLights().empty();
  if (use_fade_fbo && !has_floor_sprites && !has_light_changes) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fp.caller_draw_fbo);
    glViewport(0, 0, fp.vp_w, fp.vp_h);
    return;
  }

  // Light the steady lower floors in caller_fbo before mutating preview_light_map_
  // with this fading floor's shade resets or lights.
  if (use_fade_fbo && fp.collect_lighting && !base_lit_applied) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fp.caller_draw_fbo);
    glViewport(0, 0, fp.vp_w, fp.vp_h);
    applyCurrentLightMap(fp);
    base_lit_applied = true;
    if (has_floor_sprites) {
      fade_compositor_.bindLayer();
    }
  }

  const bool apply_floor_lighting =
      fp.collect_lighting && (use_fade_fbo || !fading_out || floor_alpha >= 0.5f);
  if (apply_floor_lighting) {
    commitFloorLighting();
  }

  if (use_fade_fbo) {
    if (fp.collect_lighting && has_floor_sprites) {
      applyCurrentLightMap(fp);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fp.caller_draw_fbo);
    glViewport(0, 0, fp.vp_w, fp.vp_h);
    if (has_floor_sprites) {
      fade_compositor_.composite(floor_alpha);
    }
  }
}

FramebufferCrop IngamePreviewRenderer::renderInternal(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const Services::ViewSettings &view_settings, int widget_w, int widget_h,
    const AnimationTicks &anim_ticks, bool show_player, int target_vp_w,
    int target_vp_h, bool crop_to_viewport,
    std::optional<int64_t> now_ms_override) {
  const Domain::Position cam_pos = show_player ? state.player.pos : state.locked_pos;
  const float walk_off_x = show_player ? state.player.walk_offset_x : 0.0f;
  const float walk_off_y = show_player ? state.player.walk_offset_y : 0.0f;
  const FramebufferCrop crop =
      computeGeometry(state.viewport, widget_w, widget_h, walk_off_x, walk_off_y);
  if (crop.fbo_width_px < 1 || crop.fbo_height_px < 1) return crop;

  const int vp_w = crop_to_viewport ? target_vp_w : crop.fbo_width_px;
  const int vp_h = crop_to_viewport ? target_vp_h : crop.fbo_height_px;
  if (vp_w < 1 || vp_h < 1) return crop;

  struct GlPreviewStateGuard {
    GLint draw_fbo = 0;
    GLint read_fbo = 0;
    std::array<GLint, 4> viewport = {0, 0, 0, 0};
    GLboolean scissor_enabled = GL_FALSE;
    GLboolean blend_enabled = GL_FALSE;
    GLint src_rgb = GL_SRC_ALPHA;
    GLint dst_rgb = GL_ONE_MINUS_SRC_ALPHA;
    GLint src_alpha = GL_ONE;
    GLint dst_alpha = GL_ZERO;
    std::array<GLfloat, 4> clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    GlPreviewStateGuard() {
      glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fbo);
      glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
      glGetIntegerv(GL_VIEWPORT, viewport.data());
      scissor_enabled = glIsEnabled(GL_SCISSOR_TEST);
      blend_enabled = glIsEnabled(GL_BLEND);
      glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
      glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
      glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
      glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
      glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_color.data());
    }
    ~GlPreviewStateGuard() {
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_fbo));
      glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_fbo));
      glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
      if (scissor_enabled == GL_TRUE) glEnable(GL_SCISSOR_TEST);
      else glDisable(GL_SCISSOR_TEST);
      glBlendFuncSeparate(static_cast<GLenum>(src_rgb), static_cast<GLenum>(dst_rgb),
                          static_cast<GLenum>(src_alpha), static_cast<GLenum>(dst_alpha));
      if (blend_enabled == GL_TRUE) glEnable(GL_BLEND);
      else glDisable(GL_BLEND);
      glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
    }
  } gl_guard;

  SpriteBatch::ScopedOverlayUniforms overlay_guard(
      sprite_batch_, RenderOverlayUniforms::clean());

  glViewport(0, 0, vp_w, vp_h);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(Config::Rendering::VIEWPORT_CLEAR.r, Config::Rendering::VIEWPORT_CLEAR.g,
               Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  const int cam_x = cam_pos.x, cam_y = cam_pos.y;
  const int cam_z = std::clamp(static_cast<int>(cam_pos.z), 0, FloorConstants::MAX_Z);
  const auto *preview_overrides =
      state.player.preview_overrides.empty() ? nullptr : &state.player.preview_overrides;
  const int first_vis = floor_calculator_.calcFirstVisibleFloor(
      map, cam_x, cam_y, cam_z,
      FloorVisibilityOptions{.preview_overrides = preview_overrides});
  const int last_vis = floor_calculator_.calcLastVisibleFloor(cam_z);
  // Match OTClient v8 (mapview.cpp:595): underground unclipped floor stays within range.
  const int unclipped_first =
      (cam_z > FloorConstants::SEA_FLOOR)
          ? std::max(cam_z - FloorConstants::AWARE_UNDERGROUND_FLOOR_RANGE,
                     static_cast<int>(FloorConstants::UNDERGROUND_FLOOR))
          : 0;

  const int64_t now_ms = now_ms_override.value_or(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start_time_).count());
  const FloorFadeUpdate fade = floor_fade_.update(
      state.floor_fade.fade_duration_ms, first_vis, last_vis, cam_x, cam_y,
      cam_z, now_ms, unclipped_first);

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
  const FrameRenderParams fp{
      .caller_draw_fbo = static_cast<uint32_t>(gl_guard.draw_fbo),
      .vp_w = vp_w,
      .vp_h = vp_h,
      .ortho_l = ortho_l,
      .ortho_t = ortho_t,
      .ortho_r = ortho_r,
      .ortho_b = ortho_b,
      .mvp = glm::ortho(ortho_l, ortho_r, ortho_b, ortho_t, -1.0f, 1.0f),
      .cam_x = cam_x,
      .cam_y = cam_y,
      .cam_z = cam_z,
      .min_gx = -kSpriteOverflowPadTiles,
      .min_gy = -kSpriteOverflowPadTiles,
      .max_gx = crop.draw_w_tiles + kSpriteOverflowPadTiles - 1,
      .max_gy = crop.draw_h_tiles + kSpriteOverflowPadTiles - 1,
      .collect_lighting = collect_lighting,
      .show_creatures = view_settings.show_creatures,
      .show_player = show_player,
      .anim_creatures = view_settings.animate_creatures,
      .walking_tile = show_player ? tile_pass_.computeWalkingTile(state.player) : Domain::Position{},
  };

  tile_pass_.beginFrame();
  bool base_lit_applied = false;
  for (int z = fade.render_start_z; z >= fade.render_end_z; --z) {
    const float floor_alpha = floor_fade_.getFloorAlpha(z);
    if (floor_alpha <= 0.0f) {
      if (z < fade.first_visible_floor) break;
      continue;
    }
    renderFloorLayer(z, floor_alpha, floor_fade_.isFloorFadingOut(z), map, state,
                     crop, fp, anim_ticks, base_lit_applied);
  }

  if (!tile_pass_.getMissingSprites().empty()) {
    sprite_manager_.requestSpritesAsync(tile_pass_.getMissingSprites());
  }
  if (collect_lighting && !base_lit_applied) {
    applyCurrentLightMap(fp);
  }
  return crop;
}

bool IngamePreviewRenderer::ensureLightOverlayInitialized() {
  if (light_overlay_init_failed_) return false;
  if (!sprite_batch_.getShaderDirectory().empty()) {
    light_overlay_.setShaderDirectory(sprite_batch_.getShaderDirectory());
  }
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

bool IngamePreviewRenderer::computePlayerHudAnchor(
    const Domain::PreviewPlayerState &player, const Domain::Position &cam_pos,
    const FramebufferCrop &crop, float widget_w, float widget_h,
    const Services::ClientDataService *client_data, float &out_x,
    float &out_y) noexcept {
  out_x = out_y = 0.0f;
  if (crop.src_w_px <= 0.0f || crop.src_h_px <= 0.0f || widget_w <= 0.0f ||
      widget_h <= 0.0f) {
    return false;
  }
  const int z_shift = cam_pos.z - player.pos.z;
  const float base_px =
      static_cast<float>(crop.virtual_center_x + (player.pos.x - cam_pos.x) -
                         z_shift) *
          kTileSizeF +
      player.walk_offset_x;
  const float base_py =
      static_cast<float>(crop.virtual_center_y + (player.pos.y - cam_pos.y) -
                         z_shift) *
          kTileSizeF +
      player.walk_offset_y;
  const Domain::Outfit eff_outfit =
      Services::GamePreview::resolveEffectivePlayerOutfit(player, client_data);
  const Services::CreatureHud::SpriteDisplacement disp =
      Services::CreatureHud::resolveSpriteDisplacement(eff_outfit, client_data);
  const float elev = std::clamp(player.current_elevation, 0.0f,
                                Config::Rendering::MAX_TILE_ELEVATION);
  out_x = ((base_px - elev - static_cast<float>(disp.x) + kTileSizeF * 0.5f -
            crop.src_x_px) /
           crop.src_w_px) *
          widget_w;
  out_y = ((base_py - elev - static_cast<float>(disp.y) - crop.src_y_px) /
           crop.src_h_px) *
          widget_h;
  return out_x >= -kTileSizeF && out_x <= widget_w + kTileSizeF &&
         out_y >= -kTileSizeF && out_y <= widget_h + kTileSizeF;
}

bool IngamePreviewRenderer::isTileCovered(
    const Domain::ChunkedMap &map, int x, int y, int z,
    const Domain::PreviewTileOverrides *preview_overrides) const {
  return floor_calculator_.isTileCovered(
      map, x, y, z, floor_fade_.getCachedFirstVisibleFloor(), preview_overrides);
}

} // namespace MapEditor::Rendering
