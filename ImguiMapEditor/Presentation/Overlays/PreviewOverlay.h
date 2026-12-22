#pragma once
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Services/ClientDataService.h"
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
              int currentFloor = -1);

  /**
   * Render tiles within specified bounds only (culling).
   */
  void
  renderCulled(ImDrawList *drawList, Services::ClientDataService *clientData,
               Services::SpriteManager *spriteManager,
               OverlaySpriteCache *spriteCache,
               const std::vector<Services::Preview::PreviewTileData> &tiles,
               const Domain::Position &anchorWorldPos,
               const Services::Preview::PreviewBounds &bounds,
               const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
               const glm::vec2 &viewportSize, float zoom,
               Services::Preview::PreviewStyle style =
                   Services::Preview::PreviewStyle::Ghost,
               const Domain::ChunkedMap *map = nullptr,
               const AnimationTicks *animTicks = nullptr,
               bool animateItems = false, bool animateCreatures = false,
               int currentFloor = -1);

private:
  void renderTile(ImDrawList *drawList, Services::ClientDataService *clientData,
                  Services::SpriteManager *spriteManager,
                  OverlaySpriteCache *spriteCache,
                  const Services::Preview::PreviewTileData &tile,
                  const Domain::Position &worldPos, int currentFloor,
                  const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
                  const glm::vec2 &viewportSize, float zoom, ImU32 tintColor,
                  const Domain::ChunkedMap *map,
                  const AnimationTicks *animTicks, bool animateItems,
                  bool animateCreatures);

  void renderItem(ImDrawList *drawList, Services::ClientDataService *clientData,
                  OverlaySpriteCache *spriteCache,
                  const Services::Preview::PreviewItemData &item,
                  const Domain::Position &worldPos, int currentFloor,
                  float &accumulatedElevation, const glm::vec2 &cameraPos,
                  const glm::vec2 &viewportPos, const glm::vec2 &viewportSize,
                  float zoom, ImU32 tintColor, const Domain::ChunkedMap *map,
                  const AnimationTicks *animTicks, bool animateItems,
                  bool applyElevation = true);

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

  // Reusable index buffer for zero-allocation diagonal tile sorting.
  std::vector<size_t> sorted_indices_;
  OutfitOverlay outfit_renderer_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  bool show_special_tiles_ = true;
};

} // namespace MapEditor::Rendering
