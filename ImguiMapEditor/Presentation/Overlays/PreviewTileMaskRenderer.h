#pragma once

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/TileMaskGpuBuffer.h"
#include "Services/Preview/PreviewTypes.h"
#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Rendering {
class GpuFrameContext;
class TileMaskOverlayRenderer;
} // namespace Rendering

namespace Services::Preview {
class ActiveStrokeDiffTracker;
} // namespace Services::Preview

namespace Presentation {

/**
 * Dedicated collaborator of PreviewOverlay owning per-layer TileMaskGpuBuffer
 * state (hover primary, hover invalid, active-stroke world mask) and styling
 * both Modern and Classic footprint/stroke masks for TileMaskOverlayRenderer.
 */
class PreviewTileMaskRenderer {
public:
  struct FootprintMaskRenderContext {
    ImDrawList *drawList = nullptr;
    const Services::Preview::PreviewFootprintMaskView *footprint = nullptr;
    const Core::HighlightSettings *highlightSettings = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    Rendering::GpuFrameContext *gpuFrameContext = nullptr;
    int viewFloor = Config::Map::GROUND_LAYER;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    ImU32 classicTintColor = 0;
    bool isPasteOrDrag = false;
    bool showAllFloors = true;
    Core::FloorVisibilityMode floorVisibilityMode =
        Core::FloorVisibilityMode::ClientVisible;
    bool suppressWash = false;
    bool subtleEraseCursor = false;
  };

  struct ActiveStrokeTileMaskContext {
    ImDrawList *drawList = nullptr;
    const Services::Preview::ActiveStrokeDiffTracker *strokeTracker = nullptr;
    const Core::HighlightSettings *highlightSettings = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    Rendering::GpuFrameContext *gpuFrameContext = nullptr;
    int viewFloor = Config::Map::GROUND_LAYER;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    bool showAllFloors = true;
    Core::FloorVisibilityMode floorVisibilityMode =
        Core::FloorVisibilityMode::ClientVisible;
  };

  PreviewTileMaskRenderer() = default;
  ~PreviewTileMaskRenderer() = default;

  PreviewTileMaskRenderer(const PreviewTileMaskRenderer &) = delete;
  PreviewTileMaskRenderer &operator=(const PreviewTileMaskRenderer &) = delete;

  void setPipeline(Rendering::TileMaskOverlayRenderer *pipeline,
                   TileMaskSubmissionQueue *queue) noexcept;

  [[nodiscard]] bool isReady() const noexcept;

  void shutdownGpu() noexcept;

  [[nodiscard]] bool renderFootprintMask(const FootprintMaskRenderContext &ctx);

  [[nodiscard]] bool
  renderActiveStrokeTileMask(const ActiveStrokeTileMaskContext &ctx);

private:
  Rendering::TileMaskOverlayRenderer *tile_mask_pipeline_ = nullptr;
  TileMaskSubmissionQueue *tile_mask_queue_ = nullptr;

  Rendering::TileMaskGpuBuffer hover_primary_mask_buf_;
  Rendering::TileMaskGpuBuffer hover_invalid_mask_buf_;
  Rendering::TileMaskGpuBuffer active_stroke_mask_buf_;
};

} // namespace Presentation
} // namespace MapEditor
