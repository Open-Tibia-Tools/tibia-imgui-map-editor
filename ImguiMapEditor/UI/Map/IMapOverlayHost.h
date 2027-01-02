#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Core/RenderLodPolicy.h"
#include "Core/TextureHandle.h"
#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Domain/Position.h"
#include "Services/Preview/PreviewTypes.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Tooltips/MapCardTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
class ITileOverrideProvider;
struct SelectionSettings;
namespace Search {
struct SearchCanvasPulseTarget;
} // namespace Search
} // namespace Domain
namespace Rendering {
struct AnimationTicks;
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class ISelectionDataProvider;
struct OverlayCollector;
class OverlaySpriteCache;
} // namespace Rendering
namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Preview {
class ActiveStrokeDiffTracker;
class PreviewTileOverrideProvider;
} // namespace Preview
namespace Selection {
struct BucketPreviewData;
struct HoverTargetInfo;
struct MagicWandPreview;
class SelectionService;
} // namespace Selection
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI {

struct OverlaySessionBinding {
  Services::Selection::SelectionService *selectionService = nullptr;
  bool clearCaches = false;
};

struct MapCardHitInfo {
  Domain::Position anchor{};
  std::string provider_id;
  uint64_t card_token = 0u;
  Services::Tooltips::MapCardInteraction interaction{};
};

struct SelectionOverlayRequest {
  ImDrawList *drawList = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  bool showGrid = true;
  bool showAllFloors = true;
  Core::FloorVisibilityMode floorVisibilityMode =
      Core::FloorVisibilityMode::ClientVisible;
  const Rendering::ISelectionDataProvider *selectionProvider = nullptr;
  const Domain::SelectionSettings *selectionSettings = nullptr;
  const Core::HighlightSettings *highlightSettings = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  const Services::ViewSettings *viewSettings = nullptr;
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  const Rendering::AnimationTicks *animTicks = nullptr;
  uint64_t mapMutationEpoch = 0;
  bool isCameraMoving = false;
  const Services::Selection::MagicWandPreview *magicWandPreview = nullptr;
  const Services::Selection::BucketPreviewData *bucketPreview = nullptr;
  const Services::Selection::HoverTargetInfo *hoverTarget = nullptr;
  glm::vec2 mousePos{0.0f, 0.0f};
  bool showDragBox = false;
  glm::vec2 dragStartScreen{0.0f, 0.0f};
  Services::Selection::SelectionOperationMode dragBoxMode =
      Services::Selection::SelectionOperationMode::Replace;
  bool showLasso = false;
  const std::vector<glm::vec2> *lassoPoints = nullptr;
  glm::vec2 lassoCurrentMouse{0.0f, 0.0f};
  Services::Selection::SelectionOperationMode lassoMode =
      Services::Selection::SelectionOperationMode::Replace;
  bool lassoShowHandles = true;
};

struct WorldOverlayRequest {
  ImDrawList *drawList = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  Rendering::OverlaySpriteCache *overlaySpriteCache = nullptr;
  const Services::ViewSettings *viewSettings = nullptr;
  const Rendering::OverlayCollector *overlayCollector = nullptr;
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  const Domain::Search::SearchCanvasPulseTarget *searchPulseTarget = nullptr;
  const Rendering::AnimationTicks *animTicks = nullptr;
  const Core::HighlightSettings *highlightSettings = nullptr;
  const Domain::ITileOverrideProvider *tileOverrides = nullptr;
  uint64_t mapMutationEpoch = 0;
  uint32_t activeHouseId = 0;
  uint16_t activeZoneId = 0;
  bool isZoneBrushActive = false;
  glm::vec2 mousePos{0.0f, 0.0f};
  bool canvasHovered = false;
};

struct PreviewOverlayRequest {
  ImDrawList *drawList = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  Services::SpriteManager *spriteManager = nullptr;
  Rendering::OverlaySpriteCache *spriteCache = nullptr;
  const std::vector<Services::Preview::PreviewTileData> *tiles = nullptr;
  Domain::Position anchorWorldPos{};
  glm::vec2 cameraPos{0.0f, 0.0f};
  glm::vec2 viewportPos{0.0f, 0.0f};
  glm::vec2 viewportSize{0.0f, 0.0f};
  float zoom = 1.0f;
  Services::Preview::PreviewStyle style =
      Services::Preview::PreviewStyle::Ghost;
  const Domain::ChunkedMap *map = nullptr;
  const Rendering::AnimationTicks *animTicks = nullptr;
  bool animateItems = false;
  bool animateCreatures = false;
  bool showSpecialTiles = true;
  bool showAllFloors = true;
  Core::FloorVisibilityMode floorVisibilityMode =
      Core::FloorVisibilityMode::ClientVisible;
  std::optional<int> currentFloor;
  uint64_t previewRevision = 0;
  uint64_t providerId = 0;
  const Core::HighlightSettings *highlightSettings = nullptr;
  const Services::ViewSettings *viewSettings = nullptr;
  uint64_t mapMutationEpoch = 0;
  const Services::Preview::PreviewTileOverrideProvider *previewTileOverrides =
      nullptr;
  const Domain::ITileOverrideProvider *effectiveTileOverrides = nullptr;
  Services::Preview::ActiveStrokeDiffTracker *activeStrokeTracker = nullptr;
  bool isPasteOrDrag = false;
  bool anchorInvariantRigid = false;
  Core::PreviewDetailTier detailTier = Core::PreviewDetailTier::FullWysiwyg;
  std::optional<Services::Preview::PreviewFootprintMaskView> footprintMask;
};

struct CursorBadgeRequest {
  ImDrawList *drawList = nullptr;
  glm::vec2 cursorScreen{0.0f, 0.0f};
  const Domain::ICoordinateTransformer *camera = nullptr;
  std::string_view text;
  uint32_t accentColorArgb = 0;
  const char *iconGlyph = nullptr;
  Core::TextureHandle swatchTex{};
};

struct StatusOverlayRequest {
  ImDrawList *drawList = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  size_t selectionCount = 0;
  bool showCursorInStatus = false;
  float framerate = 0.0f;
  size_t uniqueTileCount = 0;
};

struct TeleportPickOverlayRequest {
  ImDrawList *drawList = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  glm::vec2 mousePos{0.0f, 0.0f};
};

/**
 * Narrow UI-facing contract for map canvas overlays.
 * Implemented in Presentation/Overlays/OverlayManager so UI/Map never depends
 * on concrete Presentation overlay classes.
 */
class IMapOverlayHost {
public:
  virtual ~IMapOverlayHost() = default;

  virtual void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) = 0;
  virtual void setGpuContext(Rendering::GpuDevice *device,
                             Rendering::GpuPipelineCache *pipelines,
                             Rendering::GpuStagingRing *staging,
                             Rendering::GpuFrameContext *frame_ctx) = 0;
  virtual void releaseGpuResources() = 0;
  virtual void setActiveZoneId(uint16_t zone_id) noexcept = 0;
  virtual void setLODMode(bool enabled) = 0;
  virtual void bindSession(const OverlaySessionBinding &binding) = 0;

  [[nodiscard]] virtual bool
  isPointOverStatusOverlay(const glm::vec2 &screen_pos) const noexcept = 0;

  [[nodiscard]] virtual std::optional<MapCardHitInfo>
  hitTestMapCard(const glm::vec2 & /*screen_pos*/) const {
    return std::nullopt;
  }
  [[nodiscard]] virtual bool
  isPointOverMapCardHud(const glm::vec2 & /*screen_pos*/) const noexcept {
    return false;
  }
  virtual bool handleMapCardHudClick(const glm::vec2 & /*screen_pos*/,
                                     Services::ViewSettings & /*view_settings*/,
                                     uint8_t &out_slot) noexcept {
    out_slot = 0u;
    return false;
  }
  virtual void
  setPinnedMapCard(std::optional<uint64_t> /*card_token*/) noexcept {}
  [[nodiscard]] virtual std::span<const Core::Tooltips::MapCardSlotDescriptor>
  getRegisteredMapCardSlots() const noexcept {
    return Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots;
  }
  virtual void setMapCardChordHudState(
      const Core::Tooltips::MapCardChordHudState & /*state*/) noexcept {}

  virtual void renderSelectionOverlays(const SelectionOverlayRequest &req) = 0;
  virtual void renderWorldOverlays(const WorldOverlayRequest &req) = 0;
  virtual void renderPreviewOverlay(const PreviewOverlayRequest &req) = 0;
  virtual void renderCursorBadge(const CursorBadgeRequest &req) = 0;
  virtual void renderTeleportPickOverlay(
      const TeleportPickOverlayRequest &req) = 0;
  virtual void renderStatusOverlay(const StatusOverlayRequest &req) = 0;
};

} // namespace MapEditor::UI
