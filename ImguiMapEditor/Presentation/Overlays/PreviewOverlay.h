#pragma once
#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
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

  void setShowAllFloors(bool show) noexcept { show_all_floors_ = show; }

  void setFloorVisibilityMode(Core::FloorVisibilityMode mode) noexcept {
    floor_visibility_mode_ = mode;
  }

  /**
   * Render all preview tiles.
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
  static constexpr ImU32 kInvalidTileTint = IM_COL32(255, 64, 64, 160);

  [[nodiscard]] static constexpr ImU32 resolveTileTintU32(
      const Services::Preview::PreviewTileData &tile,
      ImU32 baseTint) noexcept {
    if (tile.is_invalid) {
      return kInvalidTileTint;
    }
    return tile.is_erase_preview ? IM_COL32_WHITE : baseTint;
  }

  [[nodiscard]] static glm::vec4 unpackImU32Tint(ImU32 color) noexcept {
    return glm::vec4(
        static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFFu) / 255.0f,
        static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFFu) / 255.0f,
        static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFFu) / 255.0f,
        static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f);
  }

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

  glm::vec2 tileToScreen(const Domain::Position &pos, int currentFloor,
                         const glm::vec2 &cameraPos,
                         const glm::vec2 &viewportPos,
                         const glm::vec2 &viewportSize, float zoom) const;

  static ImU32 getStyleColor(Services::Preview::PreviewStyle style);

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

  struct CachedEraseSpan {
    int32_t z = 0;
    int32_t y = 0;
    int32_t x0 = 0;
    int32_t x1 = 0;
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

  void resetFrameCaches();
  void rebuildFrameCache(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const Domain::ChunkedMap *map, Services::ClientDataService *clientData,
      uint32_t mapRev, uint64_t previewRevision);
  void rebuildEraseMaskSpans(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const Domain::ChunkedMap *map);
  void renderEraseMaskPass(ImDrawList *drawList,
                           const Domain::Position &anchorWorldPos,
                           int viewFloor, const glm::vec2 &cameraPos,
                           const glm::vec2 &viewportPos,
                           const glm::vec2 &viewportSize, float zoom,
                           float tileSizePx) const;
  void renderZoneAndOverlayPasses(
      ImDrawList *drawList,
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
      const glm::vec2 &viewportSize, float zoom, float tileSizePx,
      ImU32 tintColor, bool drawOutlineBorder, bool skipSpritesForLod);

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

  void emitOccluderEntryToAtlas(
      const RenderEntry &entry, const glm::vec2 &tileBasePx,
      Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager, const Domain::ChunkedMap *map,
      const AnimationTicks *animTicks, bool animateItems, bool &pending);
  void emitPreviewTileEntryToAtlas(
      const RenderEntry &entry, const Services::Preview::PreviewTileData &tile,
      const glm::vec2 &tileBasePx, ImU32 baseTintU,
      Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager, const Domain::ChunkedMap *map,
      const AnimationTicks *animTicks, bool animateItems, bool &pending);
  void rebuildAtlasInstances(
      Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager,
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
      const AnimationTicks *animTicks, bool animateItems, uint32_t mapRev,
      uint64_t atlasVer, uint64_t sprGen, size_t sprCount, int64_t animBucket,
      uint64_t previewRevision);
  void renderDeferredAtlasOverlays(
      ImDrawList *drawList, Services::ClientDataService *clientData,
      Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
      const glm::vec2 &viewportSize, float zoom,
      Services::Preview::PreviewStyle style, const AnimationTicks *animTicks,
      bool animateCreatures);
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
  std::vector<CachedEraseSpan> cached_erase_spans_;
  std::vector<CachedEraseSpan> erase_span_scratch_;
  std::vector<CachedZoneSpan> cached_zone_spans_;
  std::vector<CachedEdgeSegment> cached_zone_edges_;
  std::vector<CachedEdgeSegment> cached_outline_edges_;
  std::vector<size_t> cached_special_overlay_indices_;
  std::vector<CachedZoneSpan> span_sort_scratch_;
  Services::Preview::PreviewOcclusionScratch occlusion_scratch_;
  uint32_t lookup_gen_ = 0;
  size_t cached_erase_tile_count_ = 0;
  bool has_cached_frame_ = false;
  uint64_t cached_preview_revision_ = 0;
  const Services::Preview::PreviewTileData *cached_tiles_ptr_ = nullptr;
  size_t cached_tiles_size_ = 0;
  Domain::Position cached_anchor_{0, 0, 0};
  const Domain::ChunkedMap *cached_map_ = nullptr;
  uint32_t cached_map_revision_ = 0;
  const Services::ClientDataService *cached_client_data_ = nullptr;
  const Services::TechnicalItemRegistry *cached_tech_items_ = nullptr;
  int cached_view_floor_ = -1;
  bool cached_show_all_floors_ = true;
  Core::FloorVisibilityMode cached_floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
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
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
};

} // namespace MapEditor::Rendering
