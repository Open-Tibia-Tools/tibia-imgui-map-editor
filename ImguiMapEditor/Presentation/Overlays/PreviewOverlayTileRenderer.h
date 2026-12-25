#pragma once

#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Core/Texture.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>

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

/**
 * CPU/ImDrawList preview renderer collaborating with PreviewOverlay.
 *
 * Handles Pass 0 erase masks, Pass 1 CPU fallback sprites & SE occluders, and
 * Pass 2 zone washes, special tile indicators, and perimeter edge outlines,
 * reusing preallocated multi-cell scratch buffers with zero per-frame allocs.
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
                         const Domain::Position &worldPos, ImU32 tintColor);

  void renderOccluderTile(const EntryRenderContext &ctx,
                          const Domain::Tile &tile,
                          const Domain::Position &worldPos);

  void renderItem(const EntryRenderContext &ctx,
                  const Services::Preview::PreviewItemData &item,
                  const Domain::Position &worldPos, float &accumulatedElevation,
                  ImU32 tintColor, bool applyElevation, bool clipToCoveredCells,
                  bool previewHookSouth, bool previewHookEast,
                  uint8_t previewWallFallback, bool replaceMapHooks,
                  const Domain::ItemType *preResolvedType);

  void renderTileOverlays(ImDrawList *drawList,
                          const Services::Preview::PreviewTileData &tile,
                          const Domain::Position &worldPos, int currentFloor,
                          const glm::vec2 &cameraPos,
                          const glm::vec2 &viewportPos,
                          const glm::vec2 &viewportSize, float zoom,
                          bool showSpecialTiles) const;

  void drawEdgeSegments(ImDrawList *drawList,
                        std::span<const PreviewEdgeSegment> edges,
                        const Domain::Position &anchorWorldPos, int viewFloor,
                        const glm::vec2 &cameraPos,
                        const glm::vec2 &viewportPos,
                        const glm::vec2 &viewportSize, float zoom,
                        bool useZoneColor, ImU32 fallbackColor,
                        float thickness) const;

  Rendering::OutfitOverlay outfit_renderer_;
  PreviewMultiCellScratch<Rendering::Texture *> multi_cell_scratch_;
};

} // namespace MapEditor::Presentation
