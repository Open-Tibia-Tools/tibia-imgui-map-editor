#pragma once

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewFrameCache.h"
#include "Presentation/Overlays/PreviewOverlayAtlasRenderer.h"
#include "Presentation/Overlays/PreviewOverlaySilhouetteRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Presentation/Overlays/PreviewTileMaskRenderer.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstdint>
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
class ActiveStrokeDiffTracker;
class PreviewTileOverrideProvider;
} // namespace Preview
} // namespace MapEditor::Services

namespace MapEditor::Rendering {
struct AnimationTicks;
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class SilhouetteOverlayRenderer;
class TileMaskOverlayRenderer;
}

namespace MapEditor::UI {
class IconTextureCache;
} // namespace MapEditor::UI

namespace MapEditor::Presentation {

struct PreviewRenderRequest {
  ImDrawList *drawList = nullptr;
  const Services::ClientDataService *clientData = nullptr;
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
  Services::Preview::ActiveStrokeDiffTracker *activeStrokeTracker = nullptr;
  const Services::ViewSettings *viewSettings = nullptr;
  uint64_t mapMutationEpoch = 0;
  Rendering::GpuFrameContext *gpuFrameContext = nullptr;
  Core::PreviewDetailTier detailTier = Core::PreviewDetailTier::FullWysiwyg;
  std::optional<Services::Preview::PreviewFootprintMaskView> footprintMask;
  const UI::IconTextureCache *iconCache = nullptr;
};

/**
 * Unified preview renderer facade coordinating:
 * - PreviewTileMaskRenderer (GPU bitmask LOD, zone/erase/outline masks, active-stroke LOD)
 * - PreviewOverlayAtlasRenderer (GPU-instanced preview sprites & deferred creatures/indicators)
 * - PreviewOverlayTileRenderer (erase mask & special tile overlays)
 * - PreviewOverlaySilhouetteRenderer (Modern pixel silhouettes for WYSIWYG/active-stroke/atlas)
 */
class PreviewOverlay {
public:
  PreviewOverlay() = default;

  [[nodiscard]] bool initializeGpu(
      Rendering::GpuDevice &device, Rendering::GpuPipelineCache &pipelines,
      Rendering::GpuStagingRing *staging_ring = nullptr);
  void shutdownGpu() noexcept;

  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;
  void setTileMaskPipeline(Rendering::TileMaskOverlayRenderer *pipeline,
                           TileMaskSubmissionQueue *queue) noexcept;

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

  void render(const PreviewRenderRequest &req);

private:
  struct SpritePassOutput {
    const PreviewResolvedPartsSnapshot *resolvedParts = nullptr;
    uint64_t partsRevision = 0u;
  };

  struct SpritePassOptions {
    int viewFloor = Config::Map::GROUND_LAYER;
    bool isModern = false;
    bool needResolvedParts = false;
    bool cacheHit = false;
  };

  struct FootprintMaskOverlayOptions {
    int viewFloor = Config::Map::GROUND_LAYER;
    ImU32 tintColor = 0;
    bool showAllFloors = true;
    Core::FloorVisibilityMode visMode =
        Core::FloorVisibilityMode::ClientVisible;
    bool isPasteOrDrag = false;
    bool suppressWash = false;
    bool subtleEraseCursor = false;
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
  [[nodiscard]] SpritePassOutput
  renderSpritePass(const PreviewRenderRequest &req,
                   const SpritePassOptions &opts);
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderWysiwygSilhouettePass(const PreviewRenderRequest &req, int viewFloor);
  void renderActiveStrokePass(const PreviewRenderRequest &req, int viewFloor,
                              ImU32 tintColor);
  void renderFootprintMaskOverlay(const PreviewRenderRequest &req,
                                  const FootprintMaskOverlayOptions &opts);
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderSilhouettePass(const PreviewRenderRequest &req, int viewFloor,
                       bool isModern, const SpritePassOutput &spriteOut);
  void renderSpecialOverlaysPass(const PreviewRenderRequest &req, int viewFloor,
                                 float tileSizePx, bool silhouettePrimaryActive,
                                 bool renderTileZoneWash = false);

  PreviewOverlayAtlasRenderer atlas_renderer_;
  PreviewOverlayTileRenderer tile_renderer_;
  PreviewOverlaySilhouetteRenderer silhouette_renderer_;
  PreviewTileMaskRenderer tile_mask_renderer_;
  PreviewFrameCache frame_cache_;

  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  bool frame_cache_wysiwyg_only_ = false;
  bool show_special_tiles_ = true;
  bool show_all_floors_ = true;
  Core::FloorVisibilityMode floor_visibility_mode_ =
      Core::FloorVisibilityMode::ClientVisible;
};

} // namespace MapEditor::Presentation
