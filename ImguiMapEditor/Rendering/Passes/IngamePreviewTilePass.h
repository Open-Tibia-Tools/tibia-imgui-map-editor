#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Rendering/Visibility/FloorVisibilityCalculator.h"
#include "Services/ViewSettings.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor {

namespace Services {
class SpriteManager;
class ClientDataService;
} // namespace Services

namespace Rendering {

class SpriteBatch;

/**
 * Isolated two-pass OTClient v8 tile/creature/player pass for a single floor
 * in In-Game Preview. Owns preview sub-renderers and reusable per-frame
 * scratch buffers so the render loop stays allocation-free.
 */
class IngamePreviewTilePass {
public:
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

  struct FloorPassParams {
    int z = 7;
    int cam_x = 0;
    int cam_y = 0;
    int cam_z = 7;
    int virtual_center_x = 8;
    int virtual_center_y = 6;
    int min_gx = 0;
    int min_gy = 0;
    int max_gx = 0;
    int max_gy = 0;
    float draw_alpha = 1.0f;
    bool collect_lighting = false;
    bool show_creatures = true;
    bool animate_creatures = true;
    bool show_player = false;
    bool lifo_equal_top_order_hint = false;
    Domain::Position walking_tile{};
    std::optional<Domain::RenderParityFlags> parity_flags_override;
  };

  IngamePreviewTilePass(SpriteBatch &sprite_batch,
                        Services::SpriteManager &sprite_manager,
                        Services::ClientDataService *client_data,
                        const FloorVisibilityCalculator &floor_calculator,
                        Services::ViewSettings clean_settings);

  void beginFrame() noexcept { missing_sprites_.clear(); }

  void setRenderParityFlags(const Domain::RenderParityFlags &flags) noexcept {
    parity_flags_override_ = flags;
  }

  void clearRenderParityFlagsOverride() noexcept {
    parity_flags_override_.reset();
  }

  void setClientVersion(const Domain::ClientVersion *client) noexcept {
    client_version_ = client;
  }

  void setViewSettings(const Services::ViewSettings *view_settings) noexcept {
    view_settings_ = view_settings;
  }

  [[nodiscard]] const Domain::RenderParityFlags &
  getActiveRenderParityFlags() const noexcept {
    return active_parity_flags_;
  }

  [[nodiscard]] Domain::Position
  computeWalkingTile(const Domain::PreviewPlayerState &player) const noexcept;

  void renderFloor(const Domain::ChunkedMap &map,
                   const Domain::GamePreviewState &state,
                   const FloorPassParams &params,
                   const AnimationTicks &anim_ticks);

  [[nodiscard]] std::span<const QueuedLight> getFloorLights() const noexcept {
    return floor_lights_;
  }

  [[nodiscard]] std::span<const ShadeReset> getFloorShadeResets() const noexcept {
    return floor_shade_resets_;
  }

  [[nodiscard]] const std::vector<uint32_t> &getMissingSprites() const noexcept {
    return missing_sprites_;
  }

  [[nodiscard]] const Services::ViewSettings &getCleanSettings() const noexcept {
    return preview_clean_settings_;
  }

private:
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
    const Domain::TileOverrideList *tile_overrides = nullptr;
    bool hook_south = false;
    bool hook_east = false;
    bool draw_player_here = false;
    bool draw_map_creature = false;
    bool defer_common_after_creatures = false;
    bool tile_ground_is_flat = true;
    size_t bottom_begin = 0;
    size_t bottom_count = 0;
    size_t common_begin = 0;
    size_t common_count = 0;
    size_t on_top_begin = 0;
    size_t on_top_count = 0;
  };

  void renderGroundPass(const Domain::ChunkedMap &map,
                        const Domain::GamePreviewState &state,
                        const FloorPassParams &params,
                        const AnimationTicks &anim_ticks);

  void collectDiagonalSlots(int diag, const Domain::ChunkedMap &map,
                            const Domain::GamePreviewState &state,
                            const FloorPassParams &params);

  void emitDiagonalSlots(const Domain::GamePreviewState &state,
                         const FloorPassParams &params,
                         const AnimationTicks &anim_ticks,
                         bool player_ne_sw_before_tile, bool &player_drawn);

  void drawTileGround(const Domain::Tile &tile, int tx, int ty, int z, float px,
                      float py, float tile_alpha, bool is_player_tile,
                      const Domain::TileOverrideList *tile_overrides,
                      const AnimationTicks &anim_ticks, bool collect_lighting,
                      bool animate_podium_outfits);

  void emitPreviewItem(const ItemRenderer::RenderItem &entry, int tx, int ty,
                       int z, float px, float py, float tile_alpha,
                       bool hook_south, bool hook_east,
                       const AnimationTicks &anim_ticks, bool collect_lighting,
                       bool animate_podium_outfits, float *elev_out);

  void emitPlayerAtFloor(const Domain::GamePreviewState &state,
                         const FloorPassParams &params, float alpha,
                         const AnimationTicks &anim_ticks);

  void drawPlayer(const Domain::PreviewPlayerState &player, float px, float py,
                  float alpha, const AnimationTicks &anim_ticks,
                  bool collect_lighting, const Domain::WorldLight &server_light);

  void recordItemLight(const Domain::ItemType *type, float px, float py,
                       float elevation);

  Services::SpriteManager &sprite_manager_;
  Services::ClientDataService *client_data_;
  const FloorVisibilityCalculator &floor_calculator_;

  Services::ViewSettings preview_clean_settings_;
  const Services::ViewSettings *view_settings_ = nullptr;
  const Domain::ClientVersion *client_version_ = nullptr;
  std::optional<Domain::RenderParityFlags> parity_flags_override_;
  Domain::RenderParityFlags active_parity_flags_{};
  SpriteEmitter preview_emitter_;
  ItemRenderer preview_item_renderer_;
  GroundRenderer preview_ground_renderer_;
  CreatureRenderer preview_creature_renderer_;

  // Pre-allocated per-frame scratch buffers (zero allocations in renderFloor()).
  std::vector<uint32_t> missing_sprites_;
  std::vector<ItemRenderer::RenderItem> bottom_items_;
  std::vector<ItemRenderer::RenderItem> common_items_;
  std::vector<ItemRenderer::RenderItem> on_top_items_;
  std::vector<DiagTileSlot> diag_slots_;
  std::vector<QueuedLight> floor_lights_;
  std::vector<ShadeReset> floor_shade_resets_;
};

} // namespace Rendering
} // namespace MapEditor
