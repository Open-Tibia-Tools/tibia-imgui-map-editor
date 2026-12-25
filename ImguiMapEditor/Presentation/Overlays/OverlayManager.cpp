#include "OverlayManager.h"
#include "Application/EditorSession.h"
#include "Presentation/Overlays/DoorIndicatorOverlay.h"
#include "Presentation/Overlays/GridOverlay.h"
#include "Presentation/Overlays/HouseOverlay.h"
#include "Presentation/Overlays/OverlayRenderer.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Presentation/Overlays/StatusOverlay.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Services/Selection/SelectionService.h"
#include <utility>

namespace MapEditor {
namespace Rendering {

OverlayManager::OverlayManager() {
  door_indicator_overlay_ = std::make_unique<DoorIndicatorOverlay>();
  grid_overlay_ = std::make_unique<GridOverlay>();
  house_overlay_ = std::make_unique<HouseOverlay>();
  status_overlay_ = std::make_unique<StatusOverlay>();
  selection_overlay_ = std::make_unique<SelectionOverlay>();
  preview_overlay_ = std::make_unique<Presentation::PreviewOverlay>();
  tile_flag_overlay_ = std::make_unique<TileFlagOverlay>();
  zone_overlay_ = std::make_unique<ZoneOverlay>();
  overlay_renderer_ = std::make_unique<OverlayRenderer>();
}

OverlayManager::~OverlayManager() {
  // Unregister from any bound selection service
  if (bound_selection_service_) {
    bound_selection_service_->removeObserver(selection_overlay_.get());
  }
}

void OverlayManager::render(ImDrawList *draw_list,
                            const Domain::ICoordinateTransformer &camera,
                            const AppLogic::EditorSession *session,
                            bool is_hovered, float framerate) {
  if (!draw_list)
    return;

  // Orchestration logic can be added here.
  // Currently MapPanel orchestrates by calling get*Overlay().render(...)
}

DoorIndicatorOverlay &OverlayManager::getDoorIndicatorOverlay() {
  return *door_indicator_overlay_;
}

GridOverlay &OverlayManager::getGridOverlay() { return *grid_overlay_; }

HouseOverlay &OverlayManager::getHouseOverlay() { return *house_overlay_; }

StatusOverlay &OverlayManager::getStatusOverlay() { return *status_overlay_; }

SelectionOverlay &OverlayManager::getSelectionOverlay() {
  return *selection_overlay_;
}

Presentation::PreviewOverlay &OverlayManager::getPreviewOverlay() {
  return *preview_overlay_;
}

TileFlagOverlay &OverlayManager::getTileFlagOverlay() {
  return *tile_flag_overlay_;
}

ZoneOverlay &OverlayManager::getZoneOverlay() { return *zone_overlay_; }

OverlayRenderer &OverlayManager::getOverlayRenderer() {
  return *overlay_renderer_;
}

void OverlayManager::setLODMode(bool enabled) {
  if (overlay_renderer_) {
    overlay_renderer_->setLODMode(enabled);
  }
}

void OverlayManager::bindSelectionService(
    Services::Selection::SelectionService *service) {
  // Unregister from previous service if any
  if (bound_selection_service_ && selection_overlay_) {
    bound_selection_service_->removeObserver(selection_overlay_.get());
  }

  bound_selection_service_ = service;

  // Register with new service
  if (service && selection_overlay_) {
    service->addObserver(selection_overlay_.get());
  }
}

void OverlayManager::setSelectionProvider(
    const ISelectionDataProvider *provider) {
  if (overlay_renderer_) {
    overlay_renderer_->setSelectionProvider(provider);
  }
}

void OverlayManager::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *techItems) {
  if (preview_overlay_) {
    preview_overlay_->setTechnicalItemRegistry(techItems);
  }
}

void OverlayManager::setShaderDirectory(
    std::filesystem::path shader_directory) {
  if (selection_overlay_) {
    selection_overlay_->setShaderDirectory(shader_directory);
  }
  if (preview_overlay_) {
    preview_overlay_->setShaderDirectory(std::move(shader_directory));
  }
}

} // namespace Rendering
} // namespace MapEditor

