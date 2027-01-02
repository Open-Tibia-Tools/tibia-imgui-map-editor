#include "OverlayManager.h"

#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/Overlays/Cards/MapCardOverlay.h"
#include "Presentation/Overlays/CommittedSelectionOverlay.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Presentation/Overlays/DoorIndicatorOverlay.h"
#include "Presentation/Overlays/GridOverlay.h"
#include "Presentation/Overlays/MissingGroundOverlay.h"
#include "Presentation/Overlays/OverlayRenderer.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/SearchTargetPulseOverlay.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Presentation/Overlays/StatusOverlay.h"
#include "Presentation/Overlays/TeleportPickOverlay.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <utility>

namespace MapEditor::Presentation {

OverlayManager::OverlayManager()
    : door_indicator_overlay_(std::make_unique<Rendering::DoorIndicatorOverlay>()),
      grid_overlay_(std::make_unique<Rendering::GridOverlay>()),
      map_card_overlay_(std::make_unique<MapCardOverlay>()),
      status_overlay_(std::make_unique<StatusOverlay>()),
      committed_selection_overlay_(std::make_unique<CommittedSelectionOverlay>()),
      selection_overlay_(std::make_unique<Rendering::SelectionOverlay>()),
      preview_overlay_(std::make_unique<PreviewOverlay>()),
      tile_flag_overlay_(std::make_unique<Rendering::TileFlagOverlay>()),
      zone_overlay_(std::make_unique<Rendering::ZoneOverlay>()),
      missing_ground_overlay_(std::make_unique<Rendering::MissingGroundOverlay>()),
      creature_hud_overlay_(std::make_unique<CreatureHudOverlay>()),
      search_target_pulse_overlay_(std::make_unique<SearchTargetPulseOverlay>()),
      teleport_pick_overlay_(std::make_unique<TeleportPickOverlay>()),
      overlay_renderer_(std::make_unique<Rendering::OverlayRenderer>()),
      selection_observer_(selection_overlay_.get()) {
  if (committed_selection_overlay_) {
    committed_selection_overlay_->setSilhouettePipeline(&silhouette_pipeline_,
                                                        &silhouette_queue_);
  }
  if (selection_overlay_) {
    selection_overlay_->setSilhouettePipeline(&silhouette_pipeline_,
                                              &silhouette_queue_);
  }
  if (preview_overlay_) {
    preview_overlay_->setSilhouettePipeline(&silhouette_pipeline_,
                                            &silhouette_queue_);
    preview_overlay_->setTileMaskPipeline(&tile_mask_pipeline_,
                                          &tile_mask_queue_);
  }
  if (search_target_pulse_overlay_) {
    search_target_pulse_overlay_->setSilhouettePipeline(&silhouette_pipeline_,
                                                        &silhouette_queue_);
  }
}

OverlayManager::~OverlayManager() {
  selection_observer_.reset();
  releaseGpuResources();
}

void OverlayManager::setGpuContext(Rendering::GpuDevice *device,
                                   Rendering::GpuPipelineCache *pipelines,
                                   Rendering::GpuStagingRing *staging,
                                   Rendering::GpuFrameContext *frame_ctx) {
  const bool context_changed =
      (gpu_device_ != device || pipeline_cache_ != pipelines ||
       staging_ring_ != staging);
  gpu_device_ = device;
  pipeline_cache_ = pipelines;
  staging_ring_ = staging;
  frame_ctx_ = frame_ctx;

  if (device != nullptr && device->isValid() && pipelines != nullptr &&
      pipelines->isInitialized()) {
    if (context_changed || !silhouette_pipeline_.isInitialized() ||
        !tile_mask_pipeline_.isInitialized()) {
      if (context_changed) {
        if (preview_overlay_) {
          preview_overlay_->shutdownGpu();
        }
        clearGpuOverlayCaches();
      }
      if (context_changed || !silhouette_pipeline_.isInitialized()) {
        (void)silhouette_pipeline_.initialize(*device, *pipelines);
      }
      if (context_changed || !tile_mask_pipeline_.isInitialized()) {
        (void)tile_mask_pipeline_.initialize(*device, *pipelines);
      }
      if (preview_overlay_) {
        (void)preview_overlay_->initializeGpu(*device, *pipelines, staging);
      }
    }
  } else if (context_changed) {
    if (preview_overlay_) {
      preview_overlay_->shutdownGpu();
    }
    clearGpuOverlayCaches();
    tile_mask_pipeline_.shutdown();
    silhouette_pipeline_.shutdown();
  }
}

void OverlayManager::clearGpuOverlayCaches() noexcept {
  if (committed_selection_overlay_) {
    committed_selection_overlay_->clearCache();
  }
  if (selection_overlay_) {
    selection_overlay_->clearSilhouetteCache();
  }
  if (search_target_pulse_overlay_) {
    search_target_pulse_overlay_->clearCache();
  }
  tile_mask_queue_.clear();
  silhouette_queue_.clear();
}

void OverlayManager::releaseGpuResources() {
  if (preview_overlay_) {
    preview_overlay_->shutdownGpu();
  }
  clearGpuOverlayCaches();
  tile_mask_pipeline_.shutdown();
  silhouette_pipeline_.shutdown();
  gpu_device_ = nullptr;
  pipeline_cache_ = nullptr;
  staging_ring_ = nullptr;
  frame_ctx_ = nullptr;
}

void OverlayManager::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  technical_items_ = tech_items;
  if (preview_overlay_) {
    preview_overlay_->setTechnicalItemRegistry(tech_items);
  }
  if (committed_selection_overlay_) {
    committed_selection_overlay_->setTechnicalItemRegistry(tech_items);
  }
}

void OverlayManager::setActiveZoneId(uint16_t zone_id) noexcept {
  if (zone_overlay_) {
    zone_overlay_->setActiveZoneId(zone_id);
  }
}

void OverlayManager::setLODMode(bool enabled) {
  if (overlay_renderer_) {
    overlay_renderer_->setLODMode(enabled);
  }
  if (map_card_overlay_) {
    map_card_overlay_->setLODMode(enabled);
  }
}

void OverlayManager::bindSession(const UI::OverlaySessionBinding &binding) {
  if (binding.clearCaches) {
    if (door_indicator_overlay_) {
      door_indicator_overlay_->clearCache();
    }
    if (map_card_overlay_) {
      map_card_overlay_->clearCache();
    }
    if (missing_ground_overlay_) {
      missing_ground_overlay_->invalidateCache();
    }
    if (committed_selection_overlay_) {
      committed_selection_overlay_->clearCache();
    }
    if (selection_overlay_) {
      selection_overlay_->clearSilhouetteCache();
    }
    if (preview_overlay_) {
      preview_overlay_->clearCache();
    }
    if (search_target_pulse_overlay_) {
      search_target_pulse_overlay_->clearCache();
    }
  }
  bindSelectionService(binding.selectionService);
}

bool OverlayManager::isPointOverStatusOverlay(
    const glm::vec2 &screen_pos) const noexcept {
  return status_overlay_ && status_overlay_->isPointOverOverlay(screen_pos);
}

std::optional<UI::MapCardHitInfo>
OverlayManager::hitTestMapCard(const glm::vec2 &screen_pos) const {
  return map_card_overlay_ ? map_card_overlay_->hitTestMapCard(screen_pos)
                           : std::nullopt;
}

bool OverlayManager::isPointOverMapCardHud(
    const glm::vec2 &screen_pos) const noexcept {
  return map_card_overlay_ &&
         map_card_overlay_->isPointOverFilterHud(screen_pos);
}

bool OverlayManager::handleMapCardHudClick(
    const glm::vec2 &screen_pos, Services::ViewSettings &view_settings,
    uint8_t &out_slot) noexcept {
  if (!map_card_overlay_) {
    out_slot = 0u;
    return false;
  }
  return map_card_overlay_->handleFilterHudClick(screen_pos, view_settings,
                                                 out_slot);
}

void OverlayManager::setPinnedMapCard(
    std::optional<uint64_t> card_token) noexcept {
  if (map_card_overlay_) {
    map_card_overlay_->setPinnedMapCard(card_token);
  }
}

std::span<const Core::Tooltips::MapCardSlotDescriptor>
OverlayManager::getRegisteredMapCardSlots() const noexcept {
  return map_card_overlay_
             ? map_card_overlay_->getRegistry().getRegisteredSlots()
             : std::span<const Core::Tooltips::MapCardSlotDescriptor>(
                   Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots);
}

void OverlayManager::setMapCardChordHudState(
    const Core::Tooltips::MapCardChordHudState &state) noexcept {
  if (map_card_overlay_) {
    map_card_overlay_->setChordHudState(state);
  }
}

void OverlayManager::renderSelectionOverlays(
    const UI::SelectionOverlayRequest &req) {
  silhouette_queue_.beginFrame(frame_ctx_);
  tile_mask_queue_.beginFrame(frame_ctx_);
  if (!req.drawList || !req.camera) {
    return;
  }

  if (req.showGrid && grid_overlay_) {
    grid_overlay_->render(req.drawList, req.camera->getCameraPosition(),
                          req.camera->getViewportPos(),
                          req.camera->getViewportSize(),
                          req.camera->getZoom());
  }

  if (committed_selection_overlay_) {
    committed_selection_overlay_->render(CommittedSelectionRenderContext{
        .draw_list = req.drawList,
        .camera = req.camera,
        .map = req.map,
        .selection_provider = req.selectionProvider,
        .client_data = req.clientData,
        .sprite_manager = req.spriteManager,
        .view_settings = req.viewSettings,
        .brush_registry = req.brushRegistry,
        .technical_items = technical_items_,
        .anim_ticks = req.animTicks,
        .highlight_settings = req.highlightSettings,
        .active_floor = static_cast<int16_t>(req.camera->getCurrentFloor()),
        .show_all_floors = req.showAllFloors,
        .floor_visibility_mode = req.floorVisibilityMode,
        .map_mutation_epoch = req.mapMutationEpoch,
        .is_camera_moving = req.isCameraMoving,
    });
  }

  if (!selection_overlay_) {
    return;
  }

  if (req.selectionProvider && !req.selectionProvider->isEmpty()) {
    selection_overlay_->render(req.drawList, *req.camera, req.selectionProvider,
                               req.showAllFloors, req.floorVisibilityMode,
                               req.highlightSettings);
  }

  if (req.magicWandPreview && req.magicWandPreview->valid) {
    selection_overlay_->renderMagicWandPreview(
        req.drawList, *req.camera, *req.magicWandPreview, req.mousePos,
        req.highlightSettings);
  } else if (req.bucketPreview && req.bucketPreview->valid) {
    selection_overlay_->renderBucketPreview(req.drawList, *req.camera,
                                            *req.bucketPreview,
                                            req.highlightSettings);
  }

  if (req.selectionSettings && req.selectionSettings->hover_highlight &&
      req.hoverTarget && req.hoverTarget->isValid()) {
    selection_overlay_->renderHoverTarget(req.drawList, *req.camera,
                                          *req.hoverTarget,
                                          req.highlightSettings);
  }

  if (req.showDragBox) {
    selection_overlay_->renderDragBox(req.drawList, req.dragStartScreen,
                                      req.mousePos, req.dragBoxMode,
                                      req.highlightSettings);
    selection_overlay_->renderDragDimensions(
        req.drawList, req.dragStartScreen, req.mousePos, *req.camera,
        req.dragBoxMode, req.highlightSettings);
  }

  if (req.showLasso && req.lassoPoints && !req.lassoPoints->empty()) {
    selection_overlay_->renderLassoOverlay(
        req.drawList, *req.lassoPoints, req.lassoCurrentMouse, req.lassoMode,
        req.lassoShowHandles, req.highlightSettings);
  }
}

void OverlayManager::renderWorldOverlays(const UI::WorldOverlayRequest &req) {
  if (!req.drawList || !req.camera || !req.map || !req.viewSettings) {
    return;
  }

  const int current_floor = req.camera->getCurrentFloor();
  const int16_t floor_i16 = static_cast<int16_t>(current_floor);

  if (overlay_renderer_) {
    overlay_renderer_->render(req.drawList, *req.camera, req.map,
                              *req.viewSettings, req.overlayCollector);
  }

  if (tile_flag_overlay_) {
    tile_flag_overlay_->render(
        req.drawList, *req.camera, req.map, floor_i16,
        {.show_special_tiles = req.viewSettings->show_special_tiles &&
                               !req.viewSettings->show_as_minimap,
         .show_zone_borders = req.viewSettings->show_zone_borders,
         .always_show_zones = req.viewSettings->always_show_zones});
  }

  if (door_indicator_overlay_) {
    door_indicator_overlay_->render(
        req.drawList, *req.camera, req.map, req.clientData, req.brushRegistry,
        floor_i16, req.viewSettings->highlight_locked_doors,
        req.viewSettings->show_as_minimap);
  }

  if (zone_overlay_) {
    zone_overlay_->setActiveZoneId(req.activeZoneId);
    const bool draw_zones = Rendering::ZoneOverlay::shouldRender(
        {.map_has_zones = req.map->getFormatProfile().hasZones(),
         .show_zones = req.viewSettings->show_zones,
         .is_zone_brush_active = req.isZoneBrushActive,
         .show_as_minimap = req.viewSettings->show_as_minimap},
        req.camera->getZoom());
    zone_overlay_->render(req.drawList, *req.camera, req.map, floor_i16,
                          draw_zones, req.viewSettings->show_zone_borders);
  }

  if (missing_ground_overlay_) {
    missing_ground_overlay_->render(
        req.drawList, *req.camera, req.map, req.clientData, req.brushRegistry,
        floor_i16, req.mapMutationEpoch, req.viewSettings->show_missing_ground,
        req.viewSettings->show_as_minimap, req.tileOverrides);
  }

  if (creature_hud_overlay_) {
    creature_hud_overlay_->render(req.drawList, *req.camera, req.map,
                                  req.clientData, *req.viewSettings, floor_i16,
                                  req.tileOverrides);
  }

  if (map_card_overlay_) {
    map_card_overlay_->render(MapCardRenderParams{
        .draw_list = req.drawList,
        .camera = req.camera,
        .map = req.map,
        .client_data = req.clientData,
        .sprite_manager = req.spriteManager,
        .view_settings = req.viewSettings,
        .anim_ticks = req.animTicks,
        .tile_overrides = req.tileOverrides,
        .active_house_id = req.activeHouseId,
        .active_zone_id = req.activeZoneId,
        .is_zone_brush_active = req.isZoneBrushActive,
        .mouse_pos = req.mousePos,
        .canvas_hovered = req.canvasHovered,
    });
  }

  if (search_target_pulse_overlay_) {
    search_target_pulse_overlay_->render(
        req.drawList, *req.camera, req.map, req.clientData, req.spriteManager,
        floor_i16, req.mapMutationEpoch, req.searchPulseTarget,
        req.viewSettings, req.brushRegistry, req.animTicks,
        req.highlightSettings);
  }
}

void OverlayManager::renderPreviewOverlay(
    const UI::PreviewOverlayRequest &req) {
  if (!preview_overlay_) {
    return;
  }
  preview_overlay_->setShowSpecialTiles(req.showSpecialTiles);
  preview_overlay_->setShowAllFloors(req.showAllFloors);
  preview_overlay_->setFloorVisibilityMode(req.floorVisibilityMode);
  preview_overlay_->render(PreviewRenderRequest{
      .drawList = req.drawList,
      .clientData = req.clientData,
      .spriteManager = req.spriteManager,
      .spriteCache = req.spriteCache,
      .tiles = req.tiles,
      .anchorWorldPos = req.anchorWorldPos,
      .cameraPos = req.cameraPos,
      .viewportPos = req.viewportPos,
      .viewportSize = req.viewportSize,
      .zoom = req.zoom,
      .style = req.style,
      .map = req.map,
      .animTicks = req.animTicks,
      .animateItems = req.animateItems,
      .animateCreatures = req.animateCreatures,
      .currentFloor = req.currentFloor,
      .previewRevision = req.previewRevision,
      .providerId = req.providerId,
      .highlightSettings = req.highlightSettings,
      .isPasteOrDrag = req.isPasteOrDrag,
      .anchorInvariantRigid = req.anchorInvariantRigid,
      .previewTileOverrides = req.previewTileOverrides,
      .effectiveTileOverrides = req.effectiveTileOverrides,
      .activeStrokeTracker = req.activeStrokeTracker,
      .viewSettings = req.viewSettings,
      .mapMutationEpoch = req.mapMutationEpoch,
      .gpuFrameContext = frame_ctx_,
      .detailTier = req.detailTier,
      .footprintMask = req.footprintMask,
  });
}

void OverlayManager::renderCursorBadge(const UI::CursorBadgeRequest &req) {
  if (!selection_overlay_ || !req.drawList || !req.camera) {
    return;
  }
  selection_overlay_->renderCursorBadge(
      req.drawList, req.cursorScreen, *req.camera, req.text,
      req.accentColorArgb, req.iconGlyph, req.swatchTex);
}

void OverlayManager::renderTeleportPickOverlay(
    const UI::TeleportPickOverlayRequest &req) {
  if (!teleport_pick_overlay_ || !req.drawList || !req.camera) {
    return;
  }
  teleport_pick_overlay_->render(req.drawList, *req.camera, req.map,
                                 req.mousePos);
}

void OverlayManager::renderStatusOverlay(const UI::StatusOverlayRequest &req) {
  if (!status_overlay_ || !req.drawList || !req.camera) {
    return;
  }
  status_overlay_->render(req.drawList, *req.camera, req.selectionCount,
                          req.showCursorInStatus, req.framerate,
                          req.uniqueTileCount);
}

void OverlayManager::bindSelectionService(
    Services::Selection::SelectionService *service) {
  selection_observer_.reset(selection_overlay_ ? service : nullptr);
}

} // namespace MapEditor::Presentation
