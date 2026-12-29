#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Core/TeleportPreviewTypes.h"
#include "Core/TextureHandle.h"
#include "Domain/Position.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include <cstdint>
#include <memory>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace Rendering {

class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class IngamePreviewRenderer;
class MinimapRenderer;
class SpriteBatch;

/**
 * Offscreen GpuRenderTarget renderer and cache for Teleport Properties previews:
 * - Game tab: exact 15x11 OTClient-parity view via IngamePreviewRenderer
 *   (multi-floor visibility, 2-pass ordering, hooks, animations, lighting).
 * - Minimap tab: GPU-paged view via MinimapRenderer::renderViewTo reusing
 *   MinimapWindow's shared page/overview caches with zero VRAM duplication.
 *
 * Strictly ImGui-free.
 */
class TeleportPreviewRenderer {
public:
  TeleportPreviewRenderer(GpuDevice &device, GpuPipelineCache &pipelines,
                          GpuStagingRing &staging, SpriteBatch &sprite_batch,
                          Services::SpriteManager &sprite_manager,
                          Services::ClientDataService *client_data);
  ~TeleportPreviewRenderer();

  TeleportPreviewRenderer(const TeleportPreviewRenderer &) = delete;
  TeleportPreviewRenderer &operator=(const TeleportPreviewRenderer &) = delete;

  [[nodiscard]] Core::TeleportPreviewTexture renderGamePreview(
      GpuFrameContext &frame_ctx, uint64_t session_id,
      const Domain::ChunkedMap &map, const Domain::Position &dest,
      const Services::ViewSettings &view_settings,
      const AnimationTicks &anim_ticks, int width_px = 480,
      int height_px = 352);

  [[nodiscard]] Core::TeleportPreviewTexture renderMinimapPreview(
      GpuFrameContext &frame_ctx, uint64_t session_id,
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data,
      MinimapRenderer &minimap_renderer, const Domain::Position &dest,
      int zoom_step, bool show_all_floors,
      Core::FloorVisibilityMode floor_visibility_mode, int width_px = 480,
      int height_px = 352);

  void invalidate() noexcept;
  void invalidateForSession(uint64_t session_id) noexcept;
  void releaseGpuResources();

  [[nodiscard]] bool hadMissingSpritesOnLastGameRender() const noexcept {
    return last_had_missing_sprites_;
  }
  [[nodiscard]] uint64_t getGameRenderCount() const noexcept {
    return game_render_count_;
  }
  [[nodiscard]] uint64_t getMinimapRenderCount() const noexcept {
    return minimap_render_count_;
  }

private:
  struct GameCacheKey {
    uint64_t session_id = 0;
    const Domain::ChunkedMap *map_ptr = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    uint32_t map_rev = 0;
    Domain::Position dest{};
    int width_px = 0;
    int height_px = 0;
    uint64_t sprite_gen = 0;
    uint64_t cache_gen = 0;
    bool show_creatures = true;
    bool lighting_enabled = false;
    uint8_t server_light_intensity = 250;
    uint8_t server_light_color = 215;
    int client_ambient_percent = 0;
    int64_t item_anim_bucket = 0;
    int64_t creature_anim_bucket = 0;

    [[nodiscard]] bool operator==(const GameCacheKey &) const noexcept = default;
  };

  struct MinimapCacheKey {
    uint64_t session_id = 0;
    const Domain::ChunkedMap *map_ptr = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const MinimapRenderer *minimap_renderer = nullptr;
    uint32_t map_rev = 0;
    Domain::Position dest{};
    int zoom_step = 12;
    bool show_all_floors = true;
    Core::FloorVisibilityMode floor_visibility_mode =
        Core::FloorVisibilityMode::ClientVisible;
    int width_px = 0;
    int height_px = 0;

    [[nodiscard]] bool
    operator==(const MinimapCacheKey &) const noexcept = default;
  };

  GpuDevice &device_;
  GpuPipelineCache &pipelines_;
  GpuStagingRing &staging_;
  SpriteBatch &sprite_batch_;
  Services::SpriteManager &sprite_manager_;
  Services::ClientDataService *client_data_ = nullptr;

  std::unique_ptr<IngamePreviewRenderer> game_renderer_;
  GpuRenderTarget game_target_;
  GpuRenderTarget minimap_target_;

  GameCacheKey last_game_key_{};
  Core::TeleportPreviewTexture cached_game_tex_{};
  bool game_cache_valid_ = false;
  bool last_had_missing_sprites_ = false;
  uint64_t game_render_count_ = 0;

  MinimapCacheKey last_minimap_key_{};
  Core::TeleportPreviewTexture cached_minimap_tex_{};
  bool minimap_cache_valid_ = false;
  uint64_t minimap_render_count_ = 0;
};

} // namespace Rendering
} // namespace MapEditor
