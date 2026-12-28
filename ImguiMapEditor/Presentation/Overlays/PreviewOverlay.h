#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/PreviewFrameCache.h"
#include "Presentation/Overlays/PreviewOverlayAtlasRenderer.h"
#include "Presentation/Overlays/PreviewOverlaySilhouetteRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Tile/SpriteGeometry.h"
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
class ITileOverrideProvider;
}

namespace MapEditor::Services {
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Preview {
class PreviewTileOverrideProvider;
} // namespace Preview
} // namespace MapEditor::Services

namespace MapEditor::Rendering {
struct AnimationTicks;
class SilhouetteOverlayRenderer;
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
  const Core::HighlightSettings *highlightSettings = nullptr;
  bool isPasteOrDrag = false;
  bool anchorInvariantRigid = false;
  const Services::Preview::PreviewTileOverrideProvider *previewTileOverrides =
      nullptr;
  const Domain::ITileOverrideProvider *effectiveTileOverrides = nullptr;
  const Services::ViewSettings *viewSettings = nullptr;
  uint64_t mapMutationEpoch = 0;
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

  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;

  void clearCache() noexcept;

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
  struct ModernPerimeterCache {
    bool valid = false;
    bool builtOutline = false;
    bool builtLod = false;
    std::vector<PreviewModernZonePerimeterGroup> zoneGroups;
    std::vector<OutsetPerimeterSegment> eraseFootprintSegments;
    std::vector<OutsetPerimeterSegment> validOutlineSegments;
    std::vector<OutsetPerimeterSegment> invalidOutlineSegments;
    std::vector<OutsetPerimeterSegment> lodPerimeterSegments;
    std::vector<AreaTileSpan> lodAreaSpans;
    std::vector<Domain::Position> scratchPositions;
    std::vector<Domain::Position> scratchSorted;
    std::vector<OutsetPerimeterSegment> scratchFloorEdges;

    void clear() noexcept {
      valid = false;
      builtOutline = false;
      builtLod = false;
      for (auto &g : zoneGroups) {
        g.segments.clear();
      }
      zoneGroups.clear();
      eraseFootprintSegments.clear();
      validOutlineSegments.clear();
      invalidOutlineSegments.clear();
      lodPerimeterSegments.clear();
      lodAreaSpans.clear();
      scratchFloorEdges.clear();
    }
  };

  struct SpritePassOutput {
    const PreviewResolvedPartsSnapshot *resolvedParts = nullptr;
    uint64_t partsRevision = 0u;
  };

  void resetFrameCaches();
  void rebuildFrameCache(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const PreviewFrameCacheKey &key, bool wysiwygOnly);
  void rebuildEraseMaskSpans(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, int viewFloor,
      const Domain::ChunkedMap *map);
  void rebuildSpecialOverlays(
      const std::vector<Services::Preview::PreviewTileData> &tiles);
  void rebuildPass2Caches(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      bool drawOutlineBorder);
  void ensureCpuResolvedParts(const PreviewRenderRequest &req, int viewFloor,
                              bool cacheHit);
  void ensureModernPerimetersBuilt(
      const std::vector<Services::Preview::PreviewTileData> &tiles,
      const Domain::Position &anchorWorldPos, bool needOutline, bool needLod);
  [[nodiscard]] SpritePassOutput
  renderSpritePass(const PreviewRenderRequest &req, int viewFloor,
                   float tileSizePx, ImU32 tintColor, bool isModern,
                   bool cacheHit);
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderWysiwygSilhouettePass(const PreviewRenderRequest &req, int viewFloor);
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderSilhouettePass(const PreviewRenderRequest &req, int viewFloor,
                       bool isModern, bool skipSpritesForLod,
                       const SpritePassOutput &spriteOut);
  void renderZoneAndPerimeterPass(
      const PreviewRenderRequest &req, int viewFloor, float tileSizePx,
      ImU32 tintColor, bool isModern, bool drawOutlineBorder,
      bool skipSpritesForLod,
      const PreviewSilhouetteRenderOutcome &silOutcome);

  PreviewOverlayAtlasRenderer atlas_renderer_;
  PreviewOverlayTileRenderer tile_renderer_;
  PreviewOverlaySilhouetteRenderer silhouette_renderer_;
  PreviewFrameCache frame_cache_;
  ModernPerimeterCache modern_perimeter_cache_{};

  PreviewResolvedPartsSnapshot cpu_resolved_parts_;
  std::vector<const Domain::ItemType *> cpu_type_scratch_;
  std::vector<Rendering::SpritePartRect> cpu_part_scratch_;
  uint64_t cpu_parts_revision_ = 0;
  bool cpu_parts_valid_ = false;
  int64_t cpu_parts_item_anim_bucket_ = -1;
  int64_t cpu_parts_creature_anim_bucket_ = -1;

  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  bool frame_cache_wysiwyg_only_ = false;
  bool show_special_tiles_ = true;
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
};

} // namespace MapEditor::Presentation
