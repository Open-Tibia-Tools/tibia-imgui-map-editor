#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/PreviewLightMap.h"
#include "Rendering/Passes/FloorFadeCompositor.h"
#include "Rendering/Passes/IngameFloorFade.h"
#include "Rendering/Passes/IngamePreviewTilePass.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/ViewSettings.h"
#include <chrono>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>

namespace MapEditor {

namespace Services {
class SpriteManager;
class ClientDataService;
} // namespace Services

namespace Rendering {

class TileRenderer;

struct FramebufferCrop {
  int fbo_width_px = 0;
  int fbo_height_px = 0;
  float src_x_px = 0.0f;
  float src_y_px = 0.0f;
  float src_w_px = 0.0f;
  float src_h_px = 0.0f;
  int visible_w_tiles = 15;
  int visible_h_tiles = 11;
  int draw_w_tiles = 18;
  int draw_h_tiles = 14;
  int virtual_center_x = 8;
  int virtual_center_y = 6;
  // Normalized OpenGL UV rect for ImGui::Image (top-down ortho FBO oriented).
  float uv0_x = 0.0f;
  float uv0_y = 1.0f;
  float uv1_x = 1.0f;
  float uv1_y = 0.0f;
};

/**
 * Isolated OTClient v8 parity renderer for the Ingame Preview window.
 *
 * Orchestrates viewport geometry, GL state hygiene, floor visibility and fading
 * (FloorVisibilityCalculator + IngameFloorFade + FloorFadeCompositor), per-floor
 * tile/creature rendering (IngamePreviewTilePass), and PreviewLightMap shading.
 */
class IngamePreviewRenderer {
public:
  IngamePreviewRenderer(SpriteBatch &sprite_batch,
                        Services::SpriteManager &sprite_manager,
                        Services::ClientDataService *client_data);

  // Backwards-compatible constructor; main editor TileRenderer is intentionally
  // ignored so preview state stays strictly isolated.
  IngamePreviewRenderer(TileRenderer &unused_tile_renderer,
                        SpriteBatch &sprite_batch,
                        Services::SpriteManager &sprite_manager,
                        Services::ClientDataService *client_data);

  [[nodiscard]] static FramebufferCrop
  computeFramebufferCrop(const Domain::ViewportConfig &vp,
                         float walk_offset_x = 0.0f,
                         float walk_offset_y = 0.0f) noexcept;

  [[nodiscard]] FramebufferCrop
  computeGeometry(const Domain::ViewportConfig &vp, int widget_w, int widget_h,
                  float walk_offset_x = 0.0f,
                  float walk_offset_y = 0.0f) const noexcept;

  FramebufferCrop renderGamePreview(
      const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
      const Services::ViewSettings &view_settings, int widget_w, int widget_h,
      const AnimationTicks &anim_ticks, bool show_player,
      std::optional<int64_t> now_ms_override = std::nullopt);

  // Renders directly into a display-resolution FBO (widget_w x widget_h) using
  // cropped ortho MVP so sprites stay crisp during smooth sub-tile walking.
  FramebufferCrop renderGamePreviewToViewport(
      const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
      const Services::ViewSettings &view_settings, int widget_w, int widget_h,
      const AnimationTicks &anim_ticks, bool show_player,
      std::optional<int64_t> now_ms_override = std::nullopt);

  // Renders directly into an internally owned display-resolution FBO
  // (lround(widget_w * fb_scale_x) x lround(widget_h * fb_scale_y)), preserving
  // caller FBO/viewport state.
  FramebufferCrop renderGamePreviewToOwnedTarget(
      const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
      const Services::ViewSettings &view_settings, int widget_w, int widget_h,
      const AnimationTicks &anim_ticks, bool show_player,
      std::optional<int64_t> now_ms_override = std::nullopt,
      float fb_scale_x = 1.0f, float fb_scale_y = 1.0f);

  [[nodiscard]] uint32_t getOwnedTextureId() const noexcept {
    return owned_fbo_ ? owned_fbo_->getTextureId() : 0u;
  }
  [[nodiscard]] int getOwnedFramebufferWidth() const noexcept {
    return owned_fbo_ ? owned_fbo_->getWidth() : 0;
  }
  [[nodiscard]] int getOwnedFramebufferHeight() const noexcept {
    return owned_fbo_ ? owned_fbo_->getHeight() : 0;
  }

  // Legacy overload kept for backwards compatibility.
  void render(const Domain::ChunkedMap &map, int viewport_width,
              int viewport_height, float camera_x, float camera_y, int floor,
              float zoom, Services::ViewSettings *view_settings = nullptr);

  [[nodiscard]] Domain::Position
  screenToTile(float norm_u, float norm_v, const Domain::Position &cam_pos,
               const FramebufferCrop &crop) const noexcept;

  [[nodiscard]] static bool
  computePlayerHudAnchor(const Domain::PreviewPlayerState &player,
                         const Domain::Position &cam_pos,
                         const FramebufferCrop &crop, float widget_w,
                         float widget_h,
                         const Services::ClientDataService *client_data,
                         float &out_x, float &out_y) noexcept;

  [[nodiscard]] bool isTileCovered(
      const Domain::ChunkedMap &map, int x, int y, int z,
      const Domain::PreviewTileOverrides *preview_overrides = nullptr) const;

  void resetFloorFade() noexcept { floor_fade_.reset(); }

  void setClientVersion(const Domain::ClientVersion *client) noexcept {
    tile_pass_.setClientVersion(client);
  }

  [[nodiscard]] bool hadMissingSprites() const noexcept {
    return !tile_pass_.getMissingSprites().empty();
  }

  [[nodiscard]] static Services::ViewSettings
  makeCleanPreviewSettings() noexcept;

private:
  struct FrameRenderParams {
    uint32_t caller_draw_fbo = 0;
    int vp_w = 0;
    int vp_h = 0;
    float ortho_l = 0.0f;
    float ortho_t = 0.0f;
    float ortho_r = 0.0f;
    float ortho_b = 0.0f;
    glm::mat4 mvp{1.0f};
    int cam_x = 0;
    int cam_y = 0;
    int cam_z = 7;
    int min_gx = 0;
    int min_gy = 0;
    int max_gx = 0;
    int max_gy = 0;
    bool collect_lighting = false;
    bool show_creatures = true;
    bool show_player = false;
    bool anim_creatures = true;
    Domain::Position walking_tile{};
  };

  FramebufferCrop renderInternal(const Domain::ChunkedMap &map,
                                 const Domain::GamePreviewState &state,
                                 const Services::ViewSettings &view_settings,
                                 int widget_w, int widget_h,
                                 const AnimationTicks &anim_ticks,
                                 bool show_player, int target_vp_w,
                                 int target_vp_h, bool crop_to_viewport,
                                 std::optional<int64_t> now_ms_override);

  void applyCurrentLightMap(const FrameRenderParams &fp);
  void drawUndergroundShadow(const FrameRenderParams &fp,
                             int shadow_intensity_percent);
  void commitFloorLighting();
  void renderFloorLayer(int z, float floor_alpha, bool fading_out,
                        const Domain::ChunkedMap &map,
                        const Domain::GamePreviewState &state,
                        const FramebufferCrop &crop,
                        const FrameRenderParams &fp,
                        const AnimationTicks &anim_ticks,
                        bool &base_lit_applied);
  bool ensureLightOverlayInitialized();

  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;

  FloorVisibilityCalculator floor_calculator_;
  IngamePreviewTilePass tile_pass_;
  IngameFloorFade floor_fade_;
  FloorFadeCompositor fade_compositor_;

  PreviewLightMap preview_light_map_;
  LightOverlay light_overlay_;
  bool light_overlay_init_failed_ = false;
  std::unique_ptr<Framebuffer> owned_fbo_;

  std::chrono::steady_clock::time_point start_time_;
};

} // namespace Rendering
} // namespace MapEditor
