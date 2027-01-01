#pragma once

#include "Core/HighlightSettings.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>

namespace MapEditor::UI {
class IconTextureCache;
} // namespace MapEditor::UI

namespace MapEditor::Presentation {

struct HighlightOverlayVisuals;

/**
 * ImDrawList preview renderer collaborating with PreviewOverlay.
 *
 * Handles Pass 0 erase masks and Pass 2 special tile overlays
 * (zone washes, spawns, indicators, flags, floor-below punch).
 */
class PreviewOverlayTileRenderer {
public:
  struct ZoneOverlayContext {
    ImDrawList *drawList = nullptr;
    std::span<const Services::Preview::PreviewTileData> tiles;
    std::span<const size_t> specialOverlayIndices;
    Domain::Position anchorWorldPos{};
    int viewFloor = 7;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    float tileSizePx = 32.0f;
    bool showSpecialTiles = true;
    const Core::HighlightSettings *highlightSettings = nullptr;
    bool silhouettePrimaryActive = false;
    bool renderTileZoneWash = false;
    const UI::IconTextureCache *iconCache = nullptr;
  };

  PreviewOverlayTileRenderer() = default;

  void renderEraseMaskPass(ImDrawList *drawList,
                           std::span<const PreviewEraseSpan> eraseSpans,
                           const Domain::Position &anchorWorldPos,
                           int viewFloor, const glm::vec2 &cameraPos,
                           const glm::vec2 &viewportPos,
                           const glm::vec2 &viewportSize, float zoom,
                           float tileSizePx) const;

  void renderZoneAndOverlayPasses(const ZoneOverlayContext &ctx) const;

private:
  void renderTileOverlays(
      ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
      const Domain::Position &worldPos, int currentFloor,
      const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
      const glm::vec2 &viewportSize, float zoom, bool showSpecialTiles,
      const HighlightOverlayVisuals *modernVisuals,
      const HighlightOverlayVisuals *invalidVisuals,
      bool silhouettePrimaryActive,
      const UI::IconTextureCache *iconCache) const;
};

} // namespace MapEditor::Presentation
