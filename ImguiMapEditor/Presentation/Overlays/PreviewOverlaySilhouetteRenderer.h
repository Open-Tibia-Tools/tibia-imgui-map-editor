#pragma once

#include "Application/Selection/ActiveStrokeSilhouetteBuilder.h"
#include "Application/Selection/PreviewSilhouetteBuilder.h"
#include "Application/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Core/Config.h"
#include "Core/HighlightSettings.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
class ITileOverrideProvider;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
class SilhouetteOverlayRenderer;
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
} // namespace Services

namespace Presentation {

/**
 * Result of a single PreviewOverlaySilhouetteRenderer::render() or
 * renderWysiwyg() pass. Allows PreviewOverlay to detect LOD fallback to
 * OuterAreaPerimeterRenderer and inspect which silhouette layers were emitted.
 */
struct PreviewSilhouetteRenderOutcome {
  bool perimeter_lod_active = false;
  bool rendered_primary = false;
  bool rendered_alert = false;
  AppLogic::PreviewAlertKind alert_kind = AppLogic::PreviewAlertKind::None;
};

/**
 * Collaborator of PreviewOverlay that builds and submits Modern-mode sprite
 * silhouettes for virtual brush, autoborder, paste, drag, and erase previews.
 *
 * Owns dedicated 2-slot GPU mask textures:
 * - Slot 3a (`primary_texture_`): unified Brush / AutoBorder / Paste / Drag contour.
 * - Slot 3c (`alert_texture_`): lazy-uploaded InvalidPlacement, DoomedEntities,
 *   or LiveEraseAftermath contour + diagonal hatch.
 *
 * Shares OverlayManager's SilhouetteOverlayRenderer pipeline and
 * SilhouetteSubmissionQueue (injected non-owning). Falls back cleanly to CPU
 * contour/hatch segments when no GPU pipeline is bound or in headless tests,
 * and reuses hoisted scratch vectors for zero per-frame heap allocations.
 */
class PreviewOverlaySilhouetteRenderer {
public:
  struct ActiveStrokeRenderContext {
    ImDrawList *drawList = nullptr;
    const Domain::ICoordinateTransformer *camera = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::Preview::ActiveStrokeDiffTracker *strokeTracker = nullptr;
    const Domain::ITileOverrideProvider *replaceOverrides = nullptr;
    const Services::ClientDataService *clientData = nullptr;
    Services::SpriteManager *spriteManager = nullptr;
    const Services::ViewSettings *viewSettings = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    const Rendering::AnimationTicks *animTicks = nullptr;
    const Core::HighlightSettings *highlightSettings = nullptr;
    int viewFloor = Config::Map::GROUND_LAYER;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    uint64_t mapMutationEpoch = 0;
    double nowSec = -1.0; // < 0 samples ImGui::GetTime() when context exists
  };

  struct WysiwygRenderContext {
    ImDrawList *drawList = nullptr;
    const Domain::ICoordinateTransformer *camera = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::Preview::PreviewTileOverrideProvider *previewOverrides =
        nullptr;
    const Domain::ITileOverrideProvider *effectiveOverrides = nullptr;
    const Services::ClientDataService *clientData = nullptr;
    Services::SpriteManager *spriteManager = nullptr;
    const Services::ViewSettings *viewSettings = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    const Rendering::AnimationTicks *animTicks = nullptr;
    const Core::HighlightSettings *highlightSettings = nullptr;
    int viewFloor = Config::Map::GROUND_LAYER;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    uint64_t mapMutationEpoch = 0;
    bool isPasteOrDrag = false;
    double nowSec = -1.0; // < 0 samples ImGui::GetTime() when context exists
  };

  struct RenderContext {
    ImDrawList *drawList = nullptr;
    const Domain::ICoordinateTransformer *camera = nullptr;
    const Core::HighlightSettings *highlightSettings = nullptr;
    const PreviewResolvedPartsSnapshot *resolvedParts = nullptr;
    std::span<const Services::Preview::PreviewTileData> tiles;
    Domain::Position anchorWorldPos{};
    int viewFloor = Config::Map::GROUND_LAYER;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    Services::SpriteManager *spriteManager = nullptr;
    uint64_t previewRevision = 0;
    uint64_t providerId = 0;
    uint64_t partsRevision = 0;
    uint32_t mapRevision = 0;
    bool isPasteOrDrag = false;
    bool anchorInvariantRigid = false;
    bool hasOccluders = false;
    bool forcePerimeterLod = false;
    double nowSec = -1.0; // < 0 samples ImGui::GetTime() when context exists
  };

  PreviewOverlaySilhouetteRenderer() = default;
  ~PreviewOverlaySilhouetteRenderer() = default;

  PreviewOverlaySilhouetteRenderer(const PreviewOverlaySilhouetteRenderer &) =
      delete;
  PreviewOverlaySilhouetteRenderer &
  operator=(const PreviewOverlaySilhouetteRenderer &) = delete;

  /**
   * Binds the shared GPU silhouette pipeline and per-frame submission queue
   * owned by OverlayManager (non-owning; null-safe for headless tests).
   */
  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;

  /**
   * Clears cached CPU masks and resets GPU upload trackers while retaining
   * allocated scratch capacity and GPU texture objects.
   */
  void clearCache() noexcept;

  /**
   * Builds (or reuses cached) 3-tier viewport-clipped silhouettes for an active
   * live-mutating brush stroke driven by ActiveStrokeDiffTracker.
   */
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderActiveStroke(const ActiveStrokeRenderContext &ctx);

  /**
   * Builds (or reuses cached) 2-slot WYSIWYG silhouettes (unified Primary Gold
   * -> Alert Red) directly against TerrainPass tile overrides and emits GPU
   * callbacks or CPU fallback polylines onto drawList.
   */
  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderWysiwyg(const WysiwygRenderContext &ctx);

  /**
   * Builds (or reuses cached) Primary and Alert silhouettes for the active
   * preview and emits GPU callbacks or CPU fallback polylines onto drawList.
   */
  [[nodiscard]] PreviewSilhouetteRenderOutcome render(const RenderContext &ctx);

  [[nodiscard]] const AppLogic::PreviewSilhouetteResult &
  lastResult() const noexcept {
    return cache_.result;
  }

  [[nodiscard]] const AppLogic::WysiwygPreviewSilhouetteResult &
  lastWysiwygResult() const noexcept {
    return wysiwyg_cache_.result;
  }

  [[nodiscard]] const AppLogic::ActiveStrokeSilhouetteResult &
  lastActiveStrokeResult() const noexcept {
    return active_stroke_cache_.result;
  }

private:
  Rendering::SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  SilhouetteSubmissionQueue *submission_queue_ = nullptr;

  Rendering::SilhouetteMaskTexture primary_texture_;
  Rendering::SilhouetteMaskTexture alert_texture_;
  SilhouetteMaskUploadTracker primary_upload_tracker_{};
  SilhouetteMaskUploadTracker alert_upload_tracker_{};

  AppLogic::PreviewSilhouetteCache cache_{};
  AppLogic::WysiwygPreviewSilhouetteCache wysiwyg_cache_{};
  AppLogic::ActiveStrokeSilhouetteCache active_stroke_cache_{};
  std::vector<AppLogic::PreviewSilhouettePartInput> parts_scratch_;
  std::vector<AppLogic::PreviewSilhouetteSolidRectInput> solid_rects_scratch_;
  std::vector<Rendering::SpritePartRect> erase_rects_scratch_;
};

} // namespace Presentation
} // namespace MapEditor
