#pragma once
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <glm/glm.hpp>
#include <imgui.h>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class SpriteManager;
class TechnicalItemRegistry;
}

namespace MapEditor::Rendering {

struct AnimationTicks;

/**
 * Unified preview renderer for all preview types.
 *
 * Renders preview tiles to ImDrawList with ghost effect.
 * Reuses sprite rendering logic from ItemPreviewRenderer.
 *
 * Supports:
 * - Multi-tile items (width/height > 1)
 * - Elevation stacking
 * - Pattern variations (pattern_x, pattern_y, pattern_z)
 * - Stackables (count -> sprite index)
 * - Fluids (subtype -> pattern)
 * - Configurable ghost color tint
 */
class PreviewOverlay {
public:
  PreviewOverlay() = default;

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *techItems) noexcept {
    technical_items_ = techItems;
  }

  void setShowSpecialTiles(bool show) noexcept { show_special_tiles_ = show; }
  [[nodiscard]] bool showSpecialTiles() const noexcept {
    return show_special_tiles_;
  }

  /**
   * Render all preview tiles.
   * @param drawList ImGui draw list to render to
   * @param clientData For item type lookup
   * @param spriteManager For sprite textures
   * @param tiles Preview tiles to render (relative positions)
   * @param anchorWorldPos World position of anchor (cursor tile)
   * @param cameraPos Camera center position
   * @param viewportPos Screen position of viewport
   * @param viewportSize Size of viewport in pixels
   * @param zoom Current zoom level
   * @param style Optional rendering style
   * @param map For wall hook detection
   */
  void render(ImDrawList *drawList, Services::ClientDataService *clientData,
              Services::SpriteManager *spriteManager,
              OverlaySpriteCache *spriteCache,
              const std::vector<Services::Preview::PreviewTileData> &tiles,
              const Domain::Position &anchorWorldPos,
              const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
              const glm::vec2 &viewportSize, float zoom,
              Services::Preview::PreviewStyle style =
                  Services::Preview::PreviewStyle::Ghost,
              const Domain::ChunkedMap *map = nullptr,
              const AnimationTicks *animTicks = nullptr,
              bool animateItems = false, bool animateCreatures = false,
              int currentFloor = -1, uint64_t previewRevision = 0);

  struct ItemPatternLayout {
    int width = 1;
    int height = 1;
    int layers = 1;
    size_t patternOffset = 0;
  };

private:
  [[nodiscard]] static int
  classifyItemLayer(const Domain::ItemType *type) noexcept;

  [[nodiscard]] static ItemPatternLayout resolveItemPatternLayout(
      const Services::Preview::PreviewItemData &item,
      const Domain::ItemType &itemType, const Domain::Position &worldPos,
      const Domain::ChunkedMap *map, Services::ClientDataService *clientData,
      const AnimationTicks *animTicks, bool animateItems,
      bool previewHookSouth, bool previewHookEast, uint8_t previewWallFallback,
      bool replaceMapHooks);
  void renderTileSprites(ImDrawList *drawList,
                         Services::ClientDataService *clientData,
                         Services::SpriteManager *spriteManager,
                         OverlaySpriteCache *spriteCache,
                         const Services::Preview::PreviewTileData &tile,
                         const Domain::Position &worldPos, int currentFloor,
                         const glm::vec2 &cameraPos,
                         const glm::vec2 &viewportPos,
                         const glm::vec2 &viewportSize, float zoom,
                         ImU32 tintColor, const Domain::ChunkedMap *map,
                         const AnimationTicks *animTicks, bool animateItems,
                         bool animateCreatures);

  void renderTileOverlays(ImDrawList *drawList,
                          const Services::Preview::PreviewTileData &tile,
                          const Domain::Position &worldPos, int currentFloor,
                          const glm::vec2 &cameraPos,
                          const glm::vec2 &viewportPos,
                          const glm::vec2 &viewportSize, float zoom) const;

  void renderOccluderTile(ImDrawList *drawList,
                          Services::ClientDataService *clientData,
                          OverlaySpriteCache *spriteCache,
                          const Domain::Tile &tile,
                          const Domain::Position &worldPos, int currentFloor,
                          const glm::vec2 &cameraPos,
                          const glm::vec2 &viewportPos,
                          const glm::vec2 &viewportSize, float zoom,
                          const Domain::ChunkedMap *map,
                          const AnimationTicks *animTicks, bool animateItems);

  void renderItem(ImDrawList *drawList, Services::ClientDataService *clientData,
                  OverlaySpriteCache *spriteCache,
                  const Services::Preview::PreviewItemData &item,
                  const Domain::Position &worldPos, int currentFloor,
                  float &accumulatedElevation, const glm::vec2 &cameraPos,
                  const glm::vec2 &viewportPos, const glm::vec2 &viewportSize,
                  float zoom, ImU32 tintColor, const Domain::ChunkedMap *map,
                  const AnimationTicks *animTicks, bool animateItems,
                  bool applyElevation = true, bool clipToCoveredCells = false,
                  bool previewHookSouth = false, bool previewHookEast = false,
                  uint8_t previewWallFallback = 0,
                  bool replaceMapHooks = false,
                  const Domain::ItemType *preResolvedType = nullptr);

  /**
   * Convert tile position to screen coordinates.
   */
  glm::vec2 tileToScreen(const Domain::Position &pos, int currentFloor,
                         const glm::vec2 &cameraPos,
                         const glm::vec2 &viewportPos,
                         const glm::vec2 &viewportSize, float zoom) const;

  /**
   * Get tint color for preview style.
   */
  static ImU32 getStyleColor(Services::Preview::PreviewStyle style);

  /**
   * Check if tile is within viewport bounds.
   */
  bool isInViewport(const glm::vec2 &screenPos, const glm::vec2 &viewportPos,
                    const glm::vec2 &viewportSize, float tileSizePx) const;

  struct TileLookupSlot {
    uint64_t key = 0;
    uint32_t gen = 0;
    uint32_t zone_color = 0;
    bool is_invalid = false;
  };

  void rebuildTileLookup(
      const std::vector<Services::Preview::PreviewTileData> &tiles);
  [[nodiscard]] const TileLookupSlot *findRelativeTile(int32_t x, int32_t y,
                                                       int32_t z) const noexcept;

  struct RenderEntry {
    bool isOccluder = false;
    size_t index = 0;
    Domain::Position worldPos{};
  };

  struct CachedZoneSpan {
    int32_t z = 0;
    int32_t y = 0;
    int32_t x0 = 0;
    int32_t x1 = 0;
    uint32_t zone_color = 0;
    bool is_invalid = false;
  };

  struct CachedEdgeSegment {
    int32_t z = 0;
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t x1 = 0;
    int32_t y1 = 0;
    uint32_t zone_color = 0;
    bool is_invalid = false;
  };

  void rebuildPass2Caches(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      bool drawOutlineBorder);
  void rebuildSpecialOverlays(
      const std::vector<Services::Preview::PreviewTileData> &tiles);
  void ensurePass2ZoneGeometryBuilt(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      bool drawOutlineBorder);
  void drawEdgeSegments(ImDrawList *drawList,
                        const std::vector<CachedEdgeSegment> &edges,
                        const Domain::Position &anchorWorldPos, int viewFloor,
                        const glm::vec2 &cameraPos,
                        const glm::vec2 &viewportPos,
                        const glm::vec2 &viewportSize, float zoom,
                        bool useZoneColor, ImU32 fallbackColor,
                        float thickness) const;
  static void mergeCollinearEdges(std::vector<CachedEdgeSegment> &edges);

  bool tryRenderSpritesAtlasBatch(
      ImDrawList *drawList, Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
      const glm::vec2 &viewportSize, float zoom,
      Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
      const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
      uint64_t previewRevision, bool entriesRebuilt);

  struct AtlasCallbackPayload {
    OverlayAtlasBatch *batch = nullptr;
    const AtlasManager *atlas = nullptr;
    glm::vec2 anchor_screen_px{0.0f};
    glm::vec2 vp_pos{0.0f};
    glm::vec2 vp_size{0.0f};
    float zoom = 1.0f;
    size_t first_instance = 0;
    size_t instance_count = 0;
  };
  static void atlasBatchCallback(const ImDrawList *parent, const ImDrawCmd *cmd);

  // Reusable buffers for zero-allocation diagonal tile sorting & O(1) lookups.
  std::vector<RenderEntry> render_entries_;
  std::vector<TileLookupSlot> tile_lookup_;
  std::vector<CachedZoneSpan> cached_zone_spans_;
  std::vector<CachedEdgeSegment> cached_zone_edges_;
  std::vector<CachedEdgeSegment> cached_outline_edges_;
  std::vector<size_t> cached_special_overlay_indices_;
  std::vector<CachedZoneSpan> span_sort_scratch_;
  Services::Preview::PreviewOcclusionScratch occlusion_scratch_;
  uint32_t lookup_gen_ = 0;
  bool has_cached_frame_ = false;
  uint64_t cached_preview_revision_ = 0;
  const Services::Preview::PreviewTileData *cached_tiles_ptr_ = nullptr;
  size_t cached_tiles_size_ = 0;
  Domain::Position cached_anchor_{0, 0, 0};
  const Domain::ChunkedMap *cached_map_ = nullptr;
  uint32_t cached_map_revision_ = 0;
  const Services::ClientDataService *cached_client_data_ = nullptr;
  const Services::TechnicalItemRegistry *cached_tech_items_ = nullptr;
  struct DeferredPreviewIndicator {
    Domain::Position worldPos{};
    Core::TileIndicatorType type = Core::TileIndicatorType::None;
    bool isInvalid = false;
  };
  struct DeferredPreviewCreature {
    Domain::Position worldPos{};
    size_t tileIndex = 0;
    size_t instanceIndex = 0;
    float elevationPx = 0.0f;
  };
  OutfitOverlay outfit_renderer_;
  OverlayAtlasBatch atlas_batch_;
  std::vector<SpriteInstance> atlas_instances_;
  std::vector<DeferredPreviewIndicator> atlas_deferred_indicators_;
  std::vector<DeferredPreviewCreature> atlas_deferred_creatures_;
  bool pass2_spans_built_ = false;
  bool pass2_outline_built_ = false;
  bool has_any_zone_ = false;
  bool atlas_cache_valid_ = false;
  bool atlas_has_pending_sprites_ = false;
  uint64_t atlas_cached_preview_rev_ = 0;
  uint32_t atlas_cached_map_rev_ = 0;
  uint64_t atlas_cached_atlas_ver_ = 0;
  uint64_t atlas_cached_sprite_gen_ = 0;
  size_t atlas_cached_sprite_count_ = 0;
  int64_t atlas_cached_anim_bucket_ = -1;
  int atlas_cached_floor_ = -1;
  Domain::Position atlas_cached_anchor_{0, 0, 0};
  Services::Preview::PreviewStyle atlas_cached_style_ =
      Services::Preview::PreviewStyle::Ghost;
  AtlasCallbackPayload atlas_cb_payload_{};
  std::vector<AtlasCallbackPayload> atlas_cb_payloads_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  bool show_special_tiles_ = true;
};

} // namespace MapEditor::Rendering
