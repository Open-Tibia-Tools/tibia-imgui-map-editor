#pragma once

#include "Core/HighlightSettings.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Rendering {
struct AnimationTicks;
class OverlaySpriteCache;
} // namespace MapEditor::Rendering

namespace MapEditor::Presentation {

struct HighlightOverlayVisuals;

struct PreviewModernZonePerimeterGroup {
  uint32_t zoneColor = 0;
  bool isInvalid = false;
  std::vector<OutsetPerimeterSegment> segments;
};

/**
 * CPU/ImDrawList preview renderer collaborating with PreviewOverlay.
 *
 * Handles Pass 0 erase masks, Pass 1 CPU fallback sprites & SE occluders, and
 * Pass 2 zone washes, special tile indicators, and perimeter edge outlines,
 * reusing preallocated SpriteGeometry scratch buffers with zero per-frame
 * allocs.
 */
class PreviewOverlayTileRenderer {
public:
  struct EntryRenderContext {
    ImDrawList *drawList = nullptr;
    Services::ClientDataService *clientData = nullptr;
    Services::SpriteManager *spriteManager = nullptr;
    Rendering::OverlaySpriteCache *spriteCache = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    std::span<const Services::Preview::PreviewTileData> tiles;
    std::span<const PreviewRenderEntry> renderEntries;
    const Services::Preview::PreviewOcclusionScratch *occlusionScratch = nullptr;
    int viewFloor = 7;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    float tileSizePx = 32.0f;
    ImU32 baseTint = IM_COL32_WHITE;
    const Domain::ChunkedMap *map = nullptr;
    const Rendering::AnimationTicks *animTicks = nullptr;
    bool animateItems = false;
    bool animateCreatures = false;
    bool modernHighlight = false;
  };

  struct ZoneOverlayContext {
    ImDrawList *drawList = nullptr;
    std::span<const Services::Preview::PreviewTileData> tiles;
    std::span<const PreviewZoneSpan> zoneSpans;
    std::span<const size_t> specialOverlayIndices;
    std::span<const PreviewEdgeSegment> zoneEdges;
    std::span<const PreviewEdgeSegment> outlineEdges;
    Domain::Position anchorWorldPos{};
    int viewFloor = 7;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    float tileSizePx = 32.0f;
    ImU32 tintColor = IM_COL32_WHITE;
    bool showSpecialTiles = true;
    bool skipSpritesForLod = false;
    const Core::HighlightSettings *highlightSettings = nullptr;
    bool silhouetteAlertActive = false;
    bool silhouettePrimaryActive = false;
    bool modernDestructiveAlert = false;
    bool modernPerimeterLod = false;
    std::span<const PreviewModernZonePerimeterGroup> modernZoneGroups;
    std::span<const OutsetPerimeterSegment> modernEraseFootprint;
    std::span<const OutsetPerimeterSegment> modernValidOutline;
    std::span<const OutsetPerimeterSegment> modernInvalidOutline;
    std::span<const OutsetPerimeterSegment> modernLodPerimeter;
    std::span<const AreaTileSpan> modernLodSpans;
  };

  PreviewOverlayTileRenderer() = default;

  void renderEntries(const EntryRenderContext &ctx);

  void renderEraseMaskPass(ImDrawList *drawList,
                           std::span<const PreviewEraseSpan> eraseSpans,
                           const Domain::Position &anchorWorldPos,
                           int viewFloor, const glm::vec2 &cameraPos,
                           const glm::vec2 &viewportPos,
                           const glm::vec2 &viewportSize, float zoom,
                           float tileSizePx) const;

  void renderZoneAndOverlayPasses(const ZoneOverlayContext &ctx) const;

private:
  void renderTileSprites(const EntryRenderContext &ctx,
                         const Services::Preview::PreviewTileData &tile,
                         const Domain::Position &worldPos,
                         const Rendering::SpriteDimensionsResolver &dims);

  void renderOccluderTile(const EntryRenderContext &ctx,
                          const Domain::Tile &tile,
                          const Domain::Position &worldPos,
                          const Rendering::SpriteDimensionsResolver &dims);

  struct RenderPreviewItemOptions {
    const Services::Preview::PreviewItemData *item = nullptr;
    Domain::Position worldPos{};
    ImU32 tintColor = IM_COL32_WHITE;
    bool applyElevation = true;
    bool clipToCoveredCells = false;
    bool previewHookSouth = false;
    bool previewHookEast = false;
    bool replaceMapHooks = false;
    const Domain::ItemType *preResolvedType = nullptr;
  };

  void renderItem(const EntryRenderContext &ctx,
                  const RenderPreviewItemOptions &opts,
                  float &accumulatedElevationWorldPx,
                  const Rendering::SpriteDimensionsResolver &dims);

  void renderTileOverlays(
      ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
      const Domain::Position &worldPos, int currentFloor,
      const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
      const glm::vec2 &viewportSize, float zoom, bool showSpecialTiles,
      const HighlightOverlayVisuals *modernVisuals,
      const HighlightOverlayVisuals *invalidVisuals,
      bool silhouettePrimaryActive) const;

  void drawEdgeSegments(ImDrawList *drawList,
                        std::span<const PreviewEdgeSegment> edges,
                        const Domain::Position &anchorWorldPos, int viewFloor,
                        const glm::vec2 &cameraPos,
                        const glm::vec2 &viewportPos,
                        const glm::vec2 &viewportSize, float zoom,
                        bool useZoneColor, ImU32 fallbackColor,
                        float thickness) const;

  Rendering::OutfitOverlay outfit_renderer_;
  std::vector<const Domain::ItemType *> tile_item_types_scratch_;
  std::vector<Rendering::SpritePartRect> item_parts_scratch_;
};

} // namespace MapEditor::Presentation
