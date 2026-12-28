#pragma once

#include "Application/Selection/SearchTargetSilhouetteBuilder.h"
#include "Core/HighlightSettings.h"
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
namespace Search {
struct SearchCanvasPulseTarget;
} // namespace Search
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
class SilhouetteOverlayRenderer;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace Presentation {

/**
 * Renders a crisp silhouette highlight around a single active Search Results
 * target (item, container, or creature), pulsing for 2.0s on activation and
 * smoothly settling into a steady golden contour while Search Results stays
 * open. Falls back to a crisp square tile border only for live targets with no
 * opaque sprite (synthetic empty/spawn MissingGround tiles or invisible items).
 *
 * Uses the shared SilhouetteOverlayRenderer pipeline + SilhouetteSubmissionQueue
 * injected by OverlayManager alongside a dedicated Slot-4 SilhouetteMaskTexture
 * (and falls back cleanly to CPU contour segments when no GPU pipeline is bound
 * or in headless tests).
 */
class SearchTargetPulseOverlay {
public:
  static constexpr float kActivePulseDurationSec = 2.0f;
  static constexpr float kSettleDurationSec = 0.5f;

  SearchTargetPulseOverlay() = default;
  ~SearchTargetPulseOverlay() = default;

  SearchTargetPulseOverlay(const SearchTargetPulseOverlay &) = delete;
  SearchTargetPulseOverlay &operator=(const SearchTargetPulseOverlay &) = delete;

  /**
   * Computes normalized pulse intensity in [0, 1] from seconds elapsed since
   * the current highlight epoch began: active pulse for kActivePulseDurationSec,
   * cosine ease-out over kSettleDurationSec, then steady 0.0f thereafter.
   */
  [[nodiscard]] static float computePulseIntensity(float elapsed_sec) noexcept;

  /**
   * Binds the shared GPU silhouette pipeline and per-frame submission queue
   * owned by OverlayManager (non-owning; null-safe for headless/standalone tests).
   */
  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept;

  void clearCache() noexcept;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map,
              const Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager, int16_t floor,
              uint64_t map_mutation_epoch,
              const Domain::Search::SearchCanvasPulseTarget *pulse_target,
              const Services::ViewSettings *view_settings = nullptr,
              const Brushes::BrushRegistry *brush_registry = nullptr,
              const Rendering::AnimationTicks *anim_ticks = nullptr,
              const Core::HighlightSettings *highlight_settings = nullptr);

private:
  Rendering::SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  SilhouetteSubmissionQueue *submission_queue_ = nullptr;
  Rendering::SilhouetteMaskTexture mask_texture_;
  SilhouetteMaskUploadTracker upload_tracker_{};
  AppLogic::SearchTargetSilhouetteCache silhouette_cache_{};
  uint64_t last_pulse_epoch_ = 0;
  double pulse_start_time_ = 0.0;
};

} // namespace Presentation
} // namespace MapEditor
