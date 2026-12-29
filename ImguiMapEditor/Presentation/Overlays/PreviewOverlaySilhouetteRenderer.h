#pragma once

#include "Rendering/Selection/ActiveStrokeSilhouetteBuilder.h"
#include "Rendering/Selection/PreviewSilhouetteBuilder.h"
#include "Rendering/Selection/WysiwygPreviewSilhouetteBuilder.h"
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
 * Result of a single PreviewOverlaySilhouetteRenderer pass. Allows
 * PreviewOverlay to route LOD fallbacks to PreviewTileMaskRenderer and inspect
 * which silhouette layers were emitted.
 */
struct PreviewSilhouetteRenderOutcome {
  bool perimeter_lod_active = false;
  bool rendered_primary = false;
  bool rendered_alert = false;
  Rendering::PreviewAlertKind alert_kind = Rendering::PreviewAlertKind::None;
};

/**
 * Collaborator of PreviewOverlay that builds and submits Modern-mode pixel
 * sprite silhouettes (Slot 3a Primary + Slot 3c Alert) for active strokes,
 * WYSIWYG hover overrides, and atlas-rendered hover previews.
 */
class PreviewOverlaySilhouetteRenderer {
public:
  struct ActiveStrokeRenderContext {
    ImDrawList *drawList = nullptr;
    const Domain::ICoordinateTransformer *camera = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    Services::Preview::ActiveStrokeDiffTracker *strokeTracker = nullptr;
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
    double nowSec = -1.0; // < 0 samples ImGui::GetTime()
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
    double nowSec = -1.0; // < 0 samples ImGui::GetTime()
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
    double nowSec = -1.0; // < 0 samples ImGui::GetTime()
  };

  PreviewOverlaySilhouetteRenderer() = default;
  ~PreviewOverlaySilhouetteRenderer() = default;

  PreviewOverlaySilhouetteRenderer(const PreviewOverlaySilhouetteRenderer &) =
      delete;
  PreviewOverlaySilhouetteRenderer &
  operator=(const PreviewOverlaySilhouetteRenderer &) = delete;

  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;

  void clearCache() noexcept;

  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderActiveStroke(const ActiveStrokeRenderContext &ctx);

  [[nodiscard]] PreviewSilhouetteRenderOutcome
  renderWysiwyg(const WysiwygRenderContext &ctx);

  [[nodiscard]] PreviewSilhouetteRenderOutcome render(const RenderContext &ctx);

private:
  Rendering::SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  SilhouetteSubmissionQueue *submission_queue_ = nullptr;

  Rendering::SilhouetteMaskTexture primary_texture_;
  Rendering::SilhouetteMaskTexture alert_texture_;
  SilhouetteMaskUploadTracker primary_upload_tracker_{};
  SilhouetteMaskUploadTracker alert_upload_tracker_{};

  Rendering::PreviewSilhouetteCache cache_{};
  Rendering::WysiwygPreviewSilhouetteCache wysiwyg_cache_{};
  Rendering::ActiveStrokeSilhouetteCache active_stroke_cache_{};
  std::vector<Rendering::PreviewSilhouettePartInput> parts_scratch_;
  std::vector<Rendering::PreviewSilhouetteSolidRectInput> solid_rects_scratch_;
  std::vector<Rendering::SpritePartRect> erase_rects_scratch_;
};

} // namespace Presentation
} // namespace MapEditor
