#pragma once

#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Overlays/TileMaskOverlayRenderer.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/IMapOverlayHost.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>

namespace MapEditor {
namespace Services {
class TechnicalItemRegistry;
} // namespace Services
namespace Rendering {
class DoorIndicatorOverlay;
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class GridOverlay;
class ISelectionDataProvider;
class MissingGroundOverlay;
class OverlayRenderer;
class SelectionOverlay;
class TileFlagOverlay;
class ZoneOverlay;
} // namespace Rendering
} // namespace MapEditor

namespace MapEditor::Presentation {

class CommittedSelectionOverlay;
class CreatureHudOverlay;
class MapCardOverlay;
class PreviewOverlay;
class SearchTargetPulseOverlay;
class StatusOverlay;
class TeleportPickOverlay;

/**
 * Owns all map canvas overlay instances, the single shared GPU silhouette
 * pipeline, and the per-frame deferred silhouette submission queue,
 * orchestrating rendering through the narrow UI::IMapOverlayHost contract.
 */
class OverlayManager final : public UI::IMapOverlayHost {
public:
  OverlayManager();
  ~OverlayManager() override;

  OverlayManager(const OverlayManager &) = delete;
  OverlayManager &operator=(const OverlayManager &) = delete;

  // UI::IMapOverlayHost
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) override;
  void setGpuContext(Rendering::GpuDevice *device,
                     Rendering::GpuPipelineCache *pipelines,
                     Rendering::GpuStagingRing *staging,
                     Rendering::GpuFrameContext *frame_ctx) override;
  void releaseGpuResources() override;
  void setActiveZoneId(uint16_t zone_id) noexcept override;
  void setLODMode(bool enabled) override;
  void bindSession(const UI::OverlaySessionBinding &binding) override;

  [[nodiscard]] bool
  isPointOverStatusOverlay(const glm::vec2 &screen_pos) const noexcept override;
  [[nodiscard]] std::optional<UI::MapCardHitInfo>
  hitTestMapCard(const glm::vec2 &screen_pos) const override;
  [[nodiscard]] bool
  isPointOverMapCardHud(const glm::vec2 &screen_pos) const noexcept override;
  bool handleMapCardHudClick(const glm::vec2 &screen_pos,
                             Services::ViewSettings &view_settings,
                             uint8_t &out_slot) noexcept override;
  void setPinnedMapCard(std::optional<uint64_t> card_token) noexcept override;
  [[nodiscard]] std::span<const Core::Tooltips::MapCardSlotDescriptor>
  getRegisteredMapCardSlots() const noexcept override;
  void setMapCardChordHudState(
      const Core::Tooltips::MapCardChordHudState &state) noexcept override;

  void renderSelectionOverlays(
      const UI::SelectionOverlayRequest &req) override;
  void renderWorldOverlays(const UI::WorldOverlayRequest &req) override;
  void renderPreviewOverlay(const UI::PreviewOverlayRequest &req) override;
  void renderCursorBadge(const UI::CursorBadgeRequest &req) override;
  void renderTeleportPickOverlay(
      const UI::TeleportPickOverlayRequest &req) override;
  void renderStatusOverlay(const UI::StatusOverlayRequest &req) override;

private:
  void bindSelectionService(Services::Selection::SelectionService *service);
  void clearGpuOverlayCaches() noexcept;

  // Shared GPU silhouette shader/VAO pipeline and deferred submission queue.
  // Declared before overlays so overlays destroy before the shared pipeline.
  Rendering::GpuDevice *gpu_device_ = nullptr;
  Rendering::GpuPipelineCache *pipeline_cache_ = nullptr;
  Rendering::GpuStagingRing *staging_ring_ = nullptr;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  Rendering::SilhouetteOverlayRenderer silhouette_pipeline_;
  SilhouetteSubmissionQueue silhouette_queue_;
  Rendering::TileMaskOverlayRenderer tile_mask_pipeline_;
  TileMaskSubmissionQueue tile_mask_queue_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;

  std::unique_ptr<Rendering::DoorIndicatorOverlay> door_indicator_overlay_;
  std::unique_ptr<Rendering::GridOverlay> grid_overlay_;
  std::unique_ptr<MapCardOverlay> map_card_overlay_;
  std::unique_ptr<StatusOverlay> status_overlay_;
  std::unique_ptr<CommittedSelectionOverlay> committed_selection_overlay_;
  std::unique_ptr<Rendering::SelectionOverlay> selection_overlay_;
  std::unique_ptr<PreviewOverlay> preview_overlay_;
  std::unique_ptr<Rendering::TileFlagOverlay> tile_flag_overlay_;
  std::unique_ptr<Rendering::ZoneOverlay> zone_overlay_;
  std::unique_ptr<Rendering::MissingGroundOverlay> missing_ground_overlay_;
  std::unique_ptr<CreatureHudOverlay> creature_hud_overlay_;
  std::unique_ptr<SearchTargetPulseOverlay> search_target_pulse_overlay_;
  std::unique_ptr<TeleportPickOverlay> teleport_pick_overlay_;
  std::unique_ptr<Rendering::OverlayRenderer> overlay_renderer_;

  // Declared after selection_overlay_ so it detaches before selection_overlay_
  // is destroyed; also auto-detaches if SelectionService is destroyed first.
  Services::Selection::ScopedSelectionObserver selection_observer_;
};

} // namespace MapEditor::Presentation
