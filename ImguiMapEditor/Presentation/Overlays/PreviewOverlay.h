#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewFrameCache.h"
#include "Presentation/Overlays/PreviewOverlayAtlasRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <imgui.h>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Rendering {
struct AnimationTicks;
}

namespace MapEditor::Presentation {

struct PreviewRenderRequest {
  ImDrawList *drawList = nullptr;
  Services::ClientDataService *clientData = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  Rendering::OverlaySpriteCache *spriteCache = nullptr;
  const std::vector<Services::Preview::PreviewTileData> *tiles = nullptr;
  Domain::Position anchorWorldPos{};
  glm::vec2 cameraPos{0.0f};
  glm::vec2 viewportPos{0.0f};
  glm::vec2 viewportSize{0.0f};
  float zoom = 1.0f;
  Services::Preview::PreviewStyle style =
      Services::Preview::PreviewStyle::Ghost;
  const Domain::ChunkedMap *map = nullptr;
  const Rendering::AnimationTicks *animTicks = nullptr;
  bool animateItems = false;
  bool animateCreatures = false;
  std::optional<int> currentFloor;
  uint64_t previewRevision = 0;
  uint64_t providerId = 0;
};

/**
 * Unified ImGui preview renderer facade for all preview types.
 *
 * Coordinates cached frame geometry in PreviewFrameCache and delegates GPU
 * atlas-instanced rendering to PreviewOverlayAtlasRenderer and CPU/ImDrawList
 * rendering to PreviewOverlayTileRenderer.
 */
class PreviewOverlay {
public:
  PreviewOverlay() = default;

  void setShaderDirectory(std::filesystem::path shader_directory);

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
  void render(const PreviewRenderRequest &req);

private:
  void resetFrameCaches();
  void rebuildFrameCache(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const PreviewFrameCacheKey &key);
  void rebuildEraseMaskSpans(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const Domain::ChunkedMap *map);
  void rebuildSpecialOverlays(
      const std::vector<Services::Preview::PreviewTileData> &tiles);
  void ensurePass2ZoneGeometryBuilt(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      bool drawOutlineBorder);
  void rebuildPass2Caches(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      bool drawOutlineBorder);
  static void mergeCollinearEdges(std::vector<PreviewEdgeSegment> &edges);

  PreviewOverlayAtlasRenderer atlas_renderer_;
  PreviewOverlayTileRenderer tile_renderer_;
  PreviewFrameCache frame_cache_;

  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  bool show_special_tiles_ = true;
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
};

} // namespace MapEditor::Presentation
