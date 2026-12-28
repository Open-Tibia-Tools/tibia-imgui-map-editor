#pragma once
#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/GroundRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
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

// Forward declaration
class ISelectionDataProvider;

/**
 * Handles sprite queueing for tiles and items.
 *
 * Extracted from MapRenderer to separate tile rendering logic
 * from render pipeline orchestration.
 */
class TileRenderer {
public:
  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;

  TileRenderer(SpriteBatch &sprite_batch,
               Services::SpriteManager &sprite_manager,
               Services::ClientDataService *client_data,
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
   * Queue sprites for a single item type (white color).
   * @param accumulated_elevation Optional: tracks elevation for stacking items
   */
  void queueItem(const Domain::ItemType *item_type, float screen_x,
                 float screen_y, float size, int tile_x, int tile_y, int tile_z,
                 const AnimationTicks &anim_ticks,
                 std::vector<uint32_t> &missing_sprites, float alpha = 1.0f,
                 float *accumulated_elevation = nullptr,
                 const Domain::Item *item_inst = nullptr);

  /**
   * Queue tile sprites to a vector for caching (instead of SpriteBatch).
   * Used by chunk caching to store geometry for later replay.
   *
   * @param tile The tile to render
   * @param screen_x Screen X position (world coords, not scaled)
   * @param screen_y Screen Y position (world coords, not scaled)
   * @param anim_ticks Pre-calculated animation ticks
   * @param missing_sprites Output vector for sprites not yet loaded
   * @param output_sprites Output vector for generated sprite instances
   * @param alpha Override alpha (1.0 = normal, <1.0 = ghost)
   */
  void queueTileToCache(const Domain::Tile &tile, float screen_x,
                        float screen_y, const AnimationTicks &anim_ticks,
                        std::vector<uint32_t> &missing_sprites,
                        std::vector<SpriteInstance> &output_sprites,
                        float alpha = 1.0f);

  // Explicit coordinate overload (Performance Optimization)
  void queueTileToCache(const Domain::Tile &tile, int tile_x, int tile_y,
                        int tile_z, float screen_x, float screen_y,
                        const AnimationTicks &anim_ticks,
                        std::vector<uint32_t> &missing_sprites,
                        std::vector<SpriteInstance> &output_sprites,
                        float alpha = 1.0f);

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

  // Implemented in TileRendererDiagonal.cpp (4-stage per-diagonal ordering
  // shared by cached MDI chunk builds and dynamic immediate rendering).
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

  /**
   * Update view settings pointer.
   */
  void setViewSettings(Services::ViewSettings *settings) {
    view_settings_ = settings;
  }

  /**
   * Set current zoom level.
   * Called by MapRenderer before rendering.
   */
  void setZoom(float zoom) { current_zoom_ = zoom; }

  /**
   * Set secondary client provider for cross-version fallback.
   * When primary client doesn't have an item, lookup in secondary.
   * Items from secondary render with red tint.
   */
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

  /**
   * Set LOD active state.
   * If true, applies optimizations (e.g. simplified creature rendering).
   */
  void setLODMode(bool enabled) { is_lod_active_ = enabled; }
  [[nodiscard]] bool isLODActive() const noexcept { return is_lod_active_; }

  /**
   * Set selection data provider for rendering highlights.
   * Uses interface to decouple from SelectionService.
   */
  void setSelectionProvider(const ISelectionDataProvider *provider);

  void refreshSelectionBounds();

  [[nodiscard]] const ISelectionDataProvider *
  getSelectionProvider() const noexcept {
    return selection_provider_;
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
          saved_provider_(renderer.selection_provider_),
          saved_has_selection_(renderer.has_selection_) {
      renderer_.selection_provider_ = nullptr;
      renderer_.has_selection_ = false;
    }
    ~ScopedSelectionClear() noexcept {
      renderer_.selection_provider_ = saved_provider_;
      renderer_.has_selection_ = saved_has_selection_;
    }

    ScopedSelectionClear(const ScopedSelectionClear &) = delete;
    ScopedSelectionClear &operator=(const ScopedSelectionClear &) = delete;

  private:
    TileRenderer &renderer_;
    const ISelectionDataProvider *saved_provider_ = nullptr;
    bool saved_has_selection_ = false;
  };

private:
  bool is_lod_active_ = false;
  SpriteBatch &sprite_batch_;
  SpriteEmitter emitter_;
  Services::SpriteManager &sprite_manager_;
  Services::ClientDataService *client_data_;
  Services::ViewSettings *view_settings_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  Services::SecondaryClientHandle secondary_client_;
  const ISelectionDataProvider *selection_provider_ = nullptr;
  const Domain::ITileOverrideProvider *tile_override_provider_ = nullptr;

  // Sub-renderers (facade pattern)
  ItemRenderer item_renderer_;
  GroundRenderer ground_renderer_;
  CreatureRenderer creature_renderer_;

  // Current zoom level (set via setZoom())
  float current_zoom_ = 1.0f;
  Domain::RenderParityFlags parity_flags_{};

  // Optimization: Cached selection bounds to skip map lookups
  int32_t sel_min_x_ = 0, sel_min_y_ = 0;
  int32_t sel_max_x_ = 0, sel_max_y_ = 0;
  int16_t sel_min_z_ = 0, sel_max_z_ = 0;
  bool has_selection_ = false;

  void updateSelectionBounds();

  struct OverrideSlotStyle {
    TileColor color{1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
  };

  [[nodiscard]] static constexpr bool
  isOverrideSlotHidden(const Domain::TileOverrideView &ov,
                       bool slot_doomed) noexcept {
    return slot_doomed && ov.hide_doomed;
  }

  [[nodiscard]] static OverrideSlotStyle resolveOverrideSlotStyle(
      const Domain::TileOverrideView &ov, const TileColor &base_color,
      float base_alpha, bool slot_translucent) noexcept {
    const bool any_flagged = ov.ground_translucent ||
                             ov.creature_translucent ||
                             ov.translucent_item_mask != 0u ||
                             ov.tail_items_translucent ||
                             ov.ground_doomed || ov.creature_doomed ||
                             ov.hasAnyDoomedItem();
    const bool apply_invalid =
        ov.tint_invalid && (slot_translucent || !any_flagged);
    TileColor col = base_color;
    if (apply_invalid) {
      col.g *= 0.38f;
      col.b *= 0.38f;
    }
    const float out_alpha =
        slot_translucent ? std::clamp(ov.translucent_alpha, 0.0f, 1.0f)
                         : base_alpha;
    return {col, out_alpha};
  }

  void queueTileWithOverride(
      const Domain::Tile &tile, int tile_x, int tile_y, int tile_z,
      float screen_x, float screen_y, float zoom,
      const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector, float alpha,
      const Domain::TileOverrideView *override_view);

  void queueOverriddenChunk(
      const Domain::Chunk *chunk, int32_t chunk_wx, int32_t chunk_wy,
      int floor_z, float chunk_screen_x, float chunk_screen_y, float zoom,
      const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector, float alpha,
      std::vector<const Domain::Tile *> *tooltip_tiles,
      const Domain::ITileOverrideProvider &override_provider);

  void queueChunkDiagonals(
      const Domain::Chunk *chunk, int32_t chunk_wx, int32_t chunk_wy,
      int floor_z, float chunk_screen_x, float chunk_screen_y, float zoom,
      const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
      OverlayCollector *overlay_collector, float alpha,
      std::vector<const Domain::Tile *> *tooltip_tiles,
      const Domain::ITileOverrideProvider *override_provider);

  // Scratch buffer for avoiding allocations in hot path
  // Stores {Item*, ItemType*} to avoid redundant lookups in the OnTop pass
  std::vector<ItemRenderer::RenderItem> on_top_item_cache_;

  // Stores all items with resolved types for efficient rendering
  std::vector<ItemRenderer::RenderItem> render_cache_;

  struct ChunkDiagSlot {
    const Domain::Tile *tile = nullptr;
    int tile_x = 0;
    int tile_y = 0;
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    TileColor ground_color{1.0f, 1.0f, 1.0f};
    float item_alpha = 1.0f;
    float elevation = 0.0f;
    TileRenderMeta meta{};
    Domain::TileOverrideView override_view{};
    bool is_overridden = false;
    bool in_selection_bounds = false;
    bool hook_south = false;
    bool hook_east = false;
    bool check_tooltips = false;
    bool tile_needs_tooltip = false;
    bool defer_common_after_creatures = false;
    size_t bottom_begin = 0;
    size_t bottom_count = 0;
    size_t common_begin = 0;
    size_t common_count = 0;
    size_t on_top_begin = 0;
    size_t on_top_count = 0;
  };
  std::vector<ChunkDiagSlot> diag_slots_;
  std::vector<ItemRenderer::RenderItem> diag_bottom_cache_;
  std::vector<ItemRenderer::RenderItem> diag_common_cache_;
  std::vector<ItemRenderer::RenderItem> diag_on_top_cache_;
};

} // namespace Rendering
} // namespace MapEditor
