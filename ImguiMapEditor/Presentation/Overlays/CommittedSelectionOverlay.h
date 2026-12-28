#pragma once

#include "Application/Selection/SelectionSilhouetteBuilder.h"
#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include <cstdint>
#include <imgui.h>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
class ISelectionDataProvider;
class SilhouetteOverlayRenderer;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace Presentation {

/**
 * Per-frame input context for rendering Modern committed selections
 * (Slot 1 sprite silhouette + Tier-3 LOD solid outer area perimeter).
 */
struct CommittedSelectionRenderContext {
  ImDrawList *draw_list = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  const Rendering::ISelectionDataProvider *selection_provider = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Rendering::AnimationTicks *anim_ticks = nullptr;
  const Core::HighlightSettings *highlight_settings = nullptr;
  int16_t active_floor = 7;
  bool show_all_floors = true;
  Core::FloorVisibilityMode floor_visibility_mode =
      Core::FloorVisibilityMode::ClientVisible;
  uint64_t map_mutation_epoch = 0;
  bool is_camera_moving = false;
};

/**
 * Dedicated collaborator owned by OverlayManager that renders Modern committed
 * selections (Slot 1 GPU silhouette + Tier-3 LOD wash and solid outer area
 * perimeter).
 *
 * No-ops cleanly in Classic mode (where TerrainPass renders 0.5x shading).
 */
class CommittedSelectionOverlay {
public:
  CommittedSelectionOverlay() = default;
  ~CommittedSelectionOverlay() = default;

  CommittedSelectionOverlay(const CommittedSelectionOverlay &) = delete;
  CommittedSelectionOverlay &
  operator=(const CommittedSelectionOverlay &) = delete;

  /**
   * Binds the shared GPU silhouette pipeline and per-frame submission queue
   * owned by OverlayManager (non-owning; null-safe for headless/standalone tests).
   */
  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) noexcept {
    technical_items_ = tech_items;
  }

  void clearCache() noexcept;

  void render(const CommittedSelectionRenderContext &ctx);

private:
  Rendering::SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  SilhouetteSubmissionQueue *submission_queue_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  Rendering::SilhouetteMaskTexture mask_texture_;
  SilhouetteMaskUploadTracker upload_tracker_{};
  AppLogic::SelectionSilhouetteCache silhouette_cache_{};
  SelectionPerimeterCache perimeter_cache_{};
};

} // namespace Presentation
} // namespace MapEditor
