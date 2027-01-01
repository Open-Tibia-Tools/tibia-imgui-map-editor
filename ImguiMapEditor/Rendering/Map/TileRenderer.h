#pragma once
#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Map/TileDiagonalRenderer.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/ViewSettings.h"
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Domain {
class Chunk;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class SecondaryClientData;
class TechnicalItemRegistry;
} // namespace Services

namespace Rendering {

class ISelectionDataProvider;

/**
 * Handles sprite queueing for tiles, items, and chunks.
 *
 * Delegates creature-bearing 4-stage per-diagonal ordering to
 * TileDiagonalRenderer while keeping cached MDI chunk builds and dynamic
 * immediate rendering pixel-identical.
 */
class TileRenderer {
public:
  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;

  TileRenderer(SpriteBatch &sprite_batch,
               Services::SpriteManager &sprite_manager,
               const Services::ClientDataService *client_data,
               Services::ViewSettings *view_settings);

  /**
   * Queue all sprites for a tile (ground + items).
   * @param tile The tile to render
   * @param screen_x Screen X position
   * @param screen_y Screen Y position
   * @param zoom Current zoom level
   * @param anim_ticks Pre-calculated animation ticks
   * @param missing_sprites Output vector for sprites not yet loaded
   * @param overlay_collector Optional: Collects overlay data (tooltips, spawns,
   * etc)
   * @param alpha Override alpha (1.0 = normal, <1.0 = ghost)
   */
  void queueTile(const Domain::Tile &tile, float screen_x, float screen_y,
                 float zoom, const AnimationTicks &anim_ticks,
                 std::vector<uint32_t> &missing_sprites,
                 OverlayCollector *overlay_collector = nullptr,
                 float alpha = 1.0f);

  // Explicit coordinate overload (Performance Optimization)
  void queueTile(const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
                 float screen_x, float screen_y, float zoom,
                 const AnimationTicks &anim_ticks,
                 std::vector<uint32_t> &missing_sprites,
                 OverlayCollector *overlay_collector = nullptr,
                 float alpha = 1.0f);

  /**
   * Queue sprites for a single item type with explicit color.
   * @param accumulated_elevation Optional: tracks elevation for stacking items
   * @param sprite_id_offset Optional: offset to add to all sprite IDs (for
   * secondary client)
   */
  void queueItemWithColor(const Domain::ItemType *item_type, float screen_x,
                          float screen_y, float size, int tile_x, int tile_y,
                          int tile_z, const AnimationTicks &anim_ticks,
                          std::vector<uint32_t> &missing_sprites, float r,
                          float g, float b, float alpha = 1.0f,
                          float *accumulated_elevation = nullptr,
                          const Domain::Item *item_inst = nullptr,
                          uint32_t sprite_id_offset = 0);

  /**
   * ID-based cache generation (new architecture).
   * Outputs TileInstance with sprite_id for GPU-side UV lookup.
   */
  void queueTileToTileCache(const Domain::Tile &tile, float screen_x,
                            float screen_y, const AnimationTicks &anim_ticks,
                            std::vector<uint32_t> &missing_sprites,
                            std::vector<TileInstance> &output_tiles,
                            float alpha = 1.0f);

  void queueTileToTileCache(
      const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
      float screen_x, float screen_y, const AnimationTicks &anim_ticks,
      std::vector<uint32_t> &missing_sprites,
      std::vector<TileInstance> &output_tiles, float alpha = 1.0f,
      std::vector<AnimatedPatch> *anim_patches = nullptr,
      std::vector<const Domain::Tile *> *tooltip_tiles = nullptr,
      std::vector<CreatureAnimatedPatch> *creature_anim_patches = nullptr);

  void queueChunk(const Domain::Chunk &chunk, int floor_z,
                  float chunk_screen_x, float chunk_screen_y, float zoom,
                  const AnimationTicks &anim_ticks,
                  std::vector<uint32_t> &missing_sprites,
                  OverlayCollector *overlay_collector = nullptr,
                  float alpha = 1.0f,
                  std::vector<const Domain::Tile *> *tooltip_tiles = nullptr);

  void queueVirtualOverrideChunk(
      int32_t chunk_x, int32_t chunk_y, int floor_z, float chunk_screen_x,
      float chunk_screen_y, float zoom, const AnimationTicks &anim_ticks,
      std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector = nullptr, float alpha = 1.0f);

  void queueChunkToTileCache(
      const Domain::Chunk &chunk, int floor_z, float chunk_world_x,
      float chunk_world_y, const AnimationTicks &anim_ticks,
      std::vector<uint32_t> &missing_sprites,
      std::vector<TileInstance> &output_tiles, float alpha = 1.0f,
      std::vector<AnimatedPatch> *anim_patches = nullptr,
      std::vector<const Domain::Tile *> *tooltip_tiles = nullptr,
      std::vector<CreatureAnimatedPatch> *creature_anim_patches = nullptr,
      bool include_selection = false);

  bool hasSelectionOverlap(int32_t chunk_wx, int32_t chunk_wy,
                           int floor_z) const;
  bool canParallelPrewarm() const;
  [[nodiscard]] uint64_t getCatalogEpoch() const noexcept;
  TileRenderer createWorkerClone() const;

  void setViewSettings(Services::ViewSettings *settings) {
    view_settings_ = settings;
  }

  void setZoom(float zoom) { current_zoom_ = zoom; }

  void setSecondaryClientProvider(Services::SecondaryClientProvider provider) {
    secondary_client_.setProvider(provider);
    item_renderer_.setSecondaryClientProvider(provider);
    ground_renderer_.setSecondaryClientProvider(provider);
  }

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) noexcept {
    technical_items_ = tech_items;
    item_renderer_.setTechnicalItemRegistry(tech_items);
    ground_renderer_.setTechnicalItemRegistry(tech_items);
  }

  void setRenderParityFlags(const Domain::RenderParityFlags &flags) noexcept {
    parity_flags_ = flags;
    item_renderer_.setRenderParityFlags(flags);
  }

  [[nodiscard]] const Domain::RenderParityFlags &
  getRenderParityFlags() const noexcept {
    return parity_flags_;
  }

  void setLODMode(bool enabled) { is_lod_active_ = enabled; }
  [[nodiscard]] bool isLODActive() const noexcept { return is_lod_active_; }

  void setSelectionProvider(const ISelectionDataProvider *provider);
  void refreshSelectionBounds();

  [[nodiscard]] const ISelectionDataProvider *
  getSelectionProvider() const noexcept {
    return selection_.provider;
  }

  void setTileOverrideProvider(
      const Domain::ITileOverrideProvider *provider) noexcept {
    tile_override_provider_ = provider;
  }

  [[nodiscard]] const Domain::ITileOverrideProvider *
  getTileOverrideProvider() const noexcept {
    return tile_override_provider_;
  }

  /**
   * RAII guard that temporarily disables tile overrides on this TileRenderer
   * while baking static GPU chunk VBO caches so non-destructive preview
   * overrides can never bake into ChunkSpriteCache.
   */
  class ScopedTileOverrideClear {
  public:
    explicit ScopedTileOverrideClear(TileRenderer &renderer) noexcept
        : renderer_(renderer),
          saved_provider_(renderer.tile_override_provider_) {
      renderer_.tile_override_provider_ = nullptr;
    }
    ~ScopedTileOverrideClear() noexcept {
      renderer_.tile_override_provider_ = saved_provider_;
    }

    ScopedTileOverrideClear(const ScopedTileOverrideClear &) = delete;
    ScopedTileOverrideClear &
    operator=(const ScopedTileOverrideClear &) = delete;

  private:
    TileRenderer &renderer_;
    const Domain::ITileOverrideProvider *saved_provider_ = nullptr;
  };

  /**
   * RAII guard that temporarily disables selection tinting on this
   * TileRenderer while baking static GPU chunk VBO caches so 50% selection
   * darkening can never bake into ChunkSpriteCache.
   */
  class ScopedSelectionClear {
  public:
    explicit ScopedSelectionClear(TileRenderer &renderer) noexcept
        : renderer_(renderer),
          saved_provider_(renderer.selection_.provider),
          saved_has_selection_(renderer.selection_.has_selection) {
      renderer_.selection_.provider = nullptr;
      renderer_.selection_.has_selection = false;
    }
    ~ScopedSelectionClear() noexcept {
      renderer_.selection_.provider = saved_provider_;
      renderer_.selection_.has_selection = saved_has_selection_;
    }

    ScopedSelectionClear(const ScopedSelectionClear &) = delete;
    ScopedSelectionClear &operator=(const ScopedSelectionClear &) = delete;

  private:
    TileRenderer &renderer_;
    const ISelectionDataProvider *saved_provider_ = nullptr;
    bool saved_has_selection_ = false;
  };

private:
  struct TilePassState {
    const Domain::Tile &tile;
    Domain::Position tile_pos{};
    int tile_x = 0;
    int tile_y = 0;
    int tile_z = 0;
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    float size = 0.0f;
    float ground_alpha = 1.0f;
    float item_alpha = 1.0f;
    TileColor ground_color{1.0f, 1.0f, 1.0f};
    float accumulated_elevation = 0.0f;
    TileRenderMeta tile_meta{};
    ResolvedTileHooks tile_hooks{};
    bool is_in_selection_bounds = false;
    bool animate_creatures = false;
    bool check_tooltips = false;
    bool tile_needs_tooltip = false;
    const Domain::TileOverrideView *active_override = nullptr;
  };

  void updateSelectionBounds();

  void queueMinimapTile(const Domain::Tile &tile,
                        const Domain::Position &tile_pos,
                        bool is_in_selection_bounds, float screen_x,
                        float screen_y, float size, float alpha);
  void queueSingleTileGround(TilePassState &state,
                             const AnimationTicks &anim_ticks,
                             std::vector<uint32_t> &missing_sprites);
  void collectAndQueueTileItems(TilePassState &state,
                                const AnimationTicks &anim_ticks,
                                std::vector<uint32_t> &missing_sprites);
  void queueSingleTileCreatures(const TilePassState &state,
                                const AnimationTicks &anim_ticks,
                                std::vector<uint32_t> &missing_sprites);
  void queueSingleTileOnTopItems(TilePassState &state,
                                 const AnimationTicks &anim_ticks,
                                 std::vector<uint32_t> &missing_sprites);

  void queueTileWithOverride(
      const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
      float screen_x, float screen_y, float zoom,
      const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector, float alpha,
      const Domain::TileOverrideView *override_view);

  [[nodiscard]] TileDiagonalRenderer::RenderContext makeDiagonalContext(
      int floor_z, float zoom, const AnimationTicks &anim_ticks,
      std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector, float alpha,
      std::vector<const Domain::Tile *> *tooltip_tiles) noexcept;

  bool is_lod_active_ = false;
  SpriteBatch &sprite_batch_;
  SpriteEmitter emitter_;
  Services::SpriteManager &sprite_manager_;
  const Services::ClientDataService *client_data_;
  Services::ViewSettings *view_settings_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  Services::SecondaryClientHandle secondary_client_;
  const Domain::ITileOverrideProvider *tile_override_provider_ = nullptr;

  // Sub-renderers
  ItemRenderer item_renderer_;
  GroundRenderer ground_renderer_;
  CreatureRenderer creature_renderer_;
  TileDiagonalRenderer diagonal_renderer_;

  float current_zoom_ = 1.0f;
  Domain::RenderParityFlags parity_flags_{};
  TileSelectionBounds selection_{};

  // Hot-path single-tile scratch buffers (zero steady-state allocations)
  std::vector<ItemRenderer::RenderItem> on_top_item_cache_;
  std::vector<ItemRenderer::RenderItem> render_cache_;
};

} // namespace Rendering
} // namespace MapEditor
