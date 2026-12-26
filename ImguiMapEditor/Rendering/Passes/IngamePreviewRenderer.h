#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include "Rendering/Light/LightOverlay.h"
#include "Rendering/Light/PreviewLightMap.h"
#include "Rendering/Passes/IngameFloorFade.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/ViewSettings.h"
#include <chrono>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>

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
 * Uses its own clean ViewSettings and sub-renderers (no editor overlays,
 * selection highlights, or LOD), two-pass ground-first tile rendering,
 * OTClient viewport geometry, uniform FBO floor fading, walkingTile player
 * injection, real door/hole substitution, and PreviewLightMap shading.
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

  [[nodiscard]] bool getPlayerHudAnchor(const Domain::PreviewPlayerState &player,
                                        const Domain::Position &cam_pos,
                                        const FramebufferCrop &crop,
                                        float widget_w, float widget_h,
                                        float &out_x, float &out_y,
                                        bool &out_covered,
                                        const Domain::ChunkedMap &map) const;

  [[nodiscard]] bool isTileCovered(const Domain::ChunkedMap &map, int x, int y,
                                   int z) const;

  void resetFloorFade() noexcept { floor_fade_.reset(); }

  [[nodiscard]] static Services::ViewSettings
  makeCleanPreviewSettings() noexcept;

private:
  struct QueuedLight {
    float px = 0.0f;
    float py = 0.0f;
    uint8_t intensity = 0;
    uint8_t color = 0;
  };

  struct ShadeReset {
    int gx = 0;
    int gy = 0;
  };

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

  struct FloorRenderContext {
    int z = 7;
    int cam_x = 0;
    int cam_y = 0;
    int cam_z = 7;
    int min_gx = 0;
    int min_gy = 0;
    int max_gx = 0;
    int max_gy = 0;
    int min_diag = 0;
    int max_diag = 0;
    float draw_alpha = 1.0f;
    bool collect_lighting = false;
    bool show_creatures = true;
    bool show_player = false;
    Domain::Position walking_tile{};
  };

  struct DiagTileSlot {
    const Domain::Tile *tile = nullptr;
    const Domain::Item *ground = nullptr;
    const Domain::ItemType *gtype = nullptr;
    int tx = 0;
    int ty = 0;
    float px = 0.0f;
    float py = 0.0f;
    float tile_alpha = 1.0f;
    float elevation = 0.0f;
    bool tile_opened = false;
    bool hook_south = false;
    bool hook_east = false;
    bool draw_player_here = false;
    bool defer_common_after_creatures = false;
    bool tile_ground_is_flat = true;
    size_t bottom_begin = 0;
    size_t bottom_count = 0;
    size_t common_begin = 0;
    size_t common_count = 0;
    size_t on_top_begin = 0;
    size_t on_top_count = 0;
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

  // Implemented in IngamePreviewTilePass.cpp
  [[nodiscard]] Domain::Position
  computeWalkingTile(const Domain::PreviewPlayerState &player) const noexcept;

  void renderFloorTiles(const Domain::ChunkedMap &map,
                        const Domain::GamePreviewState &state,
                        const FramebufferCrop &crop,
                        const FloorRenderContext &fc,
                        const AnimationTicks &anim_ticks,
                        bool anim_creatures);

  void drawTileGround(const Domain::Tile &tile, int tx, int ty, int z, float px,
                      float py, float tile_alpha, bool tile_opened,
                      const AnimationTicks &anim_ticks, bool collect_lighting);

  void emitPreviewItem(const ItemRenderer::RenderItem &entry, int tx, int ty,
                       int z, float px, float py, float tile_alpha,
                       bool hook_south, bool hook_east,
                       const AnimationTicks &anim_ticks, bool collect_lighting,
                       float *elev_out);

  void drawPlayer(const Domain::PreviewPlayerState &player, float px, float py,
                  float alpha, const AnimationTicks &anim_ticks,
                  bool collect_lighting, const Domain::WorldLight &server_light);

  void recordItemLight(const Domain::ItemType *type, float px, float py,
                       float elevation);
  bool ensureLightOverlayInitialized();
  bool ensureFadeCompositorInitialized();
  void compositeFadeTexture(uint32_t texture_id, float alpha);

  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
  Services::ClientDataService *client_data_;

  // Isolated preview-only rendering stack (zero editor overlays/selection/LOD).
  Services::ViewSettings preview_clean_settings_;
  SpriteEmitter preview_emitter_;
  ItemRenderer preview_item_renderer_;
  GroundRenderer preview_ground_renderer_;
  CreatureRenderer preview_creature_renderer_;

  std::unique_ptr<FloorVisibilityCalculator> floor_calculator_;
  IngameFloorFade floor_fade_;

  PreviewLightMap preview_light_map_;
  LightOverlay light_overlay_;
  bool light_overlay_init_failed_ = false;

  // Offscreen FBO for artifact-free uniform per-floor alpha compositing.
  Framebuffer floor_fade_fbo_;
  std::unique_ptr<Shader> fade_shader_;
  DeferredVAOHandle fade_vao_;
  DeferredVBOHandle fade_vbo_;
  bool fade_init_failed_ = false;

  // Pre-allocated per-frame scratch buffers (zero allocations in render()).
  std::vector<uint32_t> missing_sprites_;
  std::vector<ItemRenderer::RenderItem> border_items_;
  std::vector<ItemRenderer::RenderItem> bottom_items_;
  std::vector<ItemRenderer::RenderItem> common_items_;
  std::vector<ItemRenderer::RenderItem> on_top_items_;
  std::vector<DiagTileSlot> diag_slots_;
  std::vector<QueuedLight> floor_lights_;
  std::vector<ShadeReset> floor_shade_resets_;

  std::chrono::steady_clock::time_point start_time_;
};

} // namespace Rendering
} // namespace MapEditor
