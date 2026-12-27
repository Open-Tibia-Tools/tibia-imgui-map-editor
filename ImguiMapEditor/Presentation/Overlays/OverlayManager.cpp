#include "OverlayManager.h"

#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Presentation/Overlays/DoorIndicatorOverlay.h"
#include "Presentation/Overlays/GridOverlay.h"
#include "Presentation/Overlays/HouseOverlay.h"
#include "Presentation/Overlays/MissingGroundOverlay.h"
#include "Presentation/Overlays/OverlayRenderer.h"
#include "Presentation/Overlays/ParityWarningOverlay.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/SearchTargetPulseOverlay.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Presentation/Overlays/StatusOverlay.h"
#include "Presentation/Overlays/TeleportPickOverlay.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <utility>

namespace MapEditor::Presentation {

namespace {

void renderBucketPreviewOverlay(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    Rendering::SelectionOverlay &selection_overlay,
    const Services::Selection::BucketPreviewData &bucket_pv,
    const Domain::SelectionSettings *selection_settings) {
  const bool draw_out =
      !selection_settings || selection_settings->bucket_preview_outline;
  std::array<float, 4> bc =
      selection_settings
          ? selection_settings->bucket_preview_color
          : Domain::SelectionSettings::kDefaultBucketPreviewColor;
  if (bucket_pv.visual_kind == Services::Map::Fill::BucketVisualKind::EraseFill) {
    bc = Domain::SelectionSettings::kDefaultBucketEraseColor;
  } else if (bucket_pv.visual_kind ==
             Services::Map::Fill::BucketVisualKind::BorderSwap) {
    bc = Domain::SelectionSettings::kDefaultBucketSwapColor;
    if (selection_settings) {
      bc[3] = selection_settings->bucket_preview_color[3];
    }
  }
  const ImU32 b_outline =
      ImGui::ColorConvertFloat4ToU32({bc[0], bc[1], bc[2], bc[3]});
  const int hatch_pct = std::clamp(
      selection_settings ? selection_settings->bucket_preview_hatch_opacity : 25,
      5, 60);
  const ImU32 b_hatch =
      (!selection_settings || selection_settings->bucket_preview_hatch)
          ? ImGui::ColorConvertFloat4ToU32(
                {bc[0], bc[1], bc[2], static_cast<float>(hatch_pct) / 100.0f})
          : 0u;
  const int wash_pct = std::clamp(
      selection_settings ? selection_settings->bucket_preview_wash_opacity : 12,
      5, 50);
  const ImU32 b_wash =
      (selection_settings && selection_settings->bucket_preview_wash)
          ? ImGui::ColorConvertFloat4ToU32(
                {bc[0], bc[1], bc[2], static_cast<float>(wash_pct) / 100.0f})
          : 0u;
  selection_overlay.renderBucketPreview(draw_list, camera, bucket_pv, b_outline,
                                        b_hatch, b_wash, draw_out);
}

} // namespace

OverlayManager::OverlayManager()
    : door_indicator_overlay_(std::make_unique<Rendering::DoorIndicatorOverlay>()),
      grid_overlay_(std::make_unique<Rendering::GridOverlay>()),
      house_overlay_(std::make_unique<Rendering::HouseOverlay>()),
      status_overlay_(std::make_unique<Rendering::StatusOverlay>()),
      selection_overlay_(std::make_unique<Rendering::SelectionOverlay>()),
      preview_overlay_(std::make_unique<PreviewOverlay>()),
      tile_flag_overlay_(std::make_unique<Rendering::TileFlagOverlay>()),
      zone_overlay_(std::make_unique<Rendering::ZoneOverlay>()),
      missing_ground_overlay_(std::make_unique<Rendering::MissingGroundOverlay>()),
      parity_warning_overlay_(std::make_unique<ParityWarningOverlay>()),
      creature_hud_overlay_(std::make_unique<CreatureHudOverlay>()),
      search_target_pulse_overlay_(std::make_unique<SearchTargetPulseOverlay>()),
      teleport_pick_overlay_(std::make_unique<TeleportPickOverlay>()),
      overlay_renderer_(std::make_unique<Rendering::OverlayRenderer>()),
      selection_observer_(selection_overlay_.get()) {}

OverlayManager::~OverlayManager() { selection_observer_.reset(); }

void OverlayManager::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  if (preview_overlay_) {
    preview_overlay_->setTechnicalItemRegistry(tech_items);
  }
}

void OverlayManager::setShaderDirectory(
    std::filesystem::path shader_directory) {
  if (selection_overlay_) {
    selection_overlay_->setShaderDirectory(shader_directory);
  }
  if (search_target_pulse_overlay_) {
    search_target_pulse_overlay_->setShaderDirectory(shader_directory);
  }
  if (preview_overlay_) {
    preview_overlay_->setShaderDirectory(std::move(shader_directory));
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
}

void OverlayManager::bindSession(const UI::OverlaySessionBinding &binding) {
  if (binding.clearCaches) {
    if (door_indicator_overlay_) {
      door_indicator_overlay_->clearCache();
    }
    if (missing_ground_overlay_) {
      missing_ground_overlay_->invalidateCache();
    }
    if (parity_warning_overlay_) {
      parity_warning_overlay_->clearCache();
    }
    if (search_target_pulse_overlay_) {
      search_target_pulse_overlay_->clearCache();
    }
  }
  if (!binding.selectionService) {
    if (status_overlay_) {
      status_overlay_->clearBounds();
    }
  }
  bindSelectionService(binding.selectionService);
  setSelectionProvider(binding.selectionProvider);
}

bool OverlayManager::isPointOverStatusOverlay(
    const glm::vec2 &screen_pos) const noexcept {
  return status_overlay_ && status_overlay_->isPointOverOverlay(screen_pos);
}

bool OverlayManager::isGpuSilhouetteAvailable() {
  return selection_overlay_ && selection_overlay_->isGpuSilhouetteAvailable();
}

void OverlayManager::renderSelectionOverlays(
    const UI::SelectionOverlayRequest &req) {
  if (!req.drawList || !req.camera) {
    return;
  }

  if (req.showGrid && grid_overlay_) {
    grid_overlay_->render(req.drawList, req.camera->getCameraPosition(),
                          req.camera->getViewportPos(),
                          req.camera->getViewportSize(),
                          req.camera->getZoom());
  }

  if (!selection_overlay_) {
    return;
  }

  if (req.selectionProvider && !req.selectionProvider->isEmpty()) {
    selection_overlay_->render(req.drawList, *req.camera, req.selectionProvider,
                               req.showAllFloors, req.floorVisibilityMode);
  }

  const auto &hc_outline =
      req.selectionSettings
          ? req.selectionSettings->hover_highlight_color
          : Domain::SelectionSettings::kDefaultHoverHighlightColor;
  const ImU32 hover_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(hc_outline[0], hc_outline[1], hc_outline[2], hc_outline[3]));
  ImU32 hatch_col = 0;
  if (req.selectionSettings && req.selectionSettings->hover_highlight_hatch) {
    const auto &hc = req.selectionSettings->hover_highlight_hatch_sync_color
                         ? req.selectionSettings->hover_highlight_color
                         : req.selectionSettings->hover_highlight_hatch_color;
    const float hatch_a =
        static_cast<float>(std::clamp(
            req.selectionSettings->hover_highlight_hatch_opacity, 5, 60)) /
        100.0f;
    hatch_col =
        ImGui::ColorConvertFloat4ToU32(ImVec4(hc[0], hc[1], hc[2], hatch_a));
  }

  if (req.magicWandPreview && req.magicWandPreview->valid) {
    selection_overlay_->renderMagicWandPreview(
        req.drawList, *req.camera, *req.magicWandPreview, req.mousePos,
        hover_col, hatch_col);
  } else if (req.bucketPreview && req.bucketPreview->valid) {
    renderBucketPreviewOverlay(req.drawList, *req.camera, *selection_overlay_,
                               *req.bucketPreview, req.selectionSettings);
  }

  if (req.selectionSettings && req.selectionSettings->hover_highlight &&
      req.hoverTarget && req.hoverTarget->isValid()) {
    selection_overlay_->renderHoverTarget(
        req.drawList, *req.camera, *req.hoverTarget, hover_col, hatch_col);
  }

  if (req.showDragBox) {
    selection_overlay_->renderDragBox(req.drawList, req.dragStartScreen,
                                      req.mousePos, req.dragBoxMode);
    selection_overlay_->renderDragDimensions(
        req.drawList, req.dragStartScreen, req.mousePos, *req.camera,
        req.dragBoxMode);
  }

  if (req.showLasso && req.lassoPoints && !req.lassoPoints->empty()) {
    selection_overlay_->renderLassoOverlay(
        req.drawList, *req.lassoPoints, req.lassoCurrentMouse, req.lassoMode,
        req.lassoShowHandles);
  }
}

void OverlayManager::renderWorldOverlays(const UI::WorldOverlayRequest &req) {
  if (!req.drawList || !req.camera || !req.map || !req.viewSettings) {
    return;
  }

  const int current_floor = req.camera->getCurrentFloor();
  const int16_t floor_i16 = static_cast<int16_t>(current_floor);

  setSelectionProvider(req.selectionProvider);
  if (overlay_renderer_) {
    overlay_renderer_->render(
        req.map, req.clientData, req.spriteManager, req.overlaySpriteCache,
        *req.viewSettings, req.camera->getViewportPos(),
        req.camera->getViewportSize(), req.camera->getCameraPosition(),
        req.camera->getZoom(), current_floor, req.overlayCollector);
  }

  if (tile_flag_overlay_) {
    tile_flag_overlay_->render(
        req.drawList, *req.camera, req.map, floor_i16,
        req.viewSettings->show_special_tiles &&
            !req.viewSettings->show_as_minimap,
        req.viewSettings->show_zone_borders,
        req.viewSettings->always_show_zones);
  }

  if (house_overlay_) {
    house_overlay_->render(req.drawList, *req.camera, req.map, floor_i16,
                           req.viewSettings->show_houses,
                           req.viewSettings->show_as_minimap,
                           req.activeHouseId);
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
        req.map->getFormatProfile().hasZones(), req.viewSettings->show_zones,
        req.isZoneBrushActive, req.viewSettings->show_as_minimap,
        req.camera->getZoom());
    zone_overlay_->render(req.drawList, *req.camera, req.map, floor_i16,
                          draw_zones, req.viewSettings->show_zone_borders);
  }

  if (missing_ground_overlay_) {
    missing_ground_overlay_->render(
        req.drawList, *req.camera, req.map, req.clientData, req.brushRegistry,
        floor_i16, req.mapMutationEpoch, req.viewSettings->show_missing_ground,
        req.viewSettings->show_as_minimap);
  }

  if (parity_warning_overlay_) {
    parity_warning_overlay_->render(
        req.drawList, *req.camera, req.map, floor_i16,
        req.viewSettings->show_parity_warnings &&
            !req.viewSettings->show_as_minimap);
  }

  if (creature_hud_overlay_) {
    creature_hud_overlay_->render(req.drawList, *req.camera, req.map,
                                  req.clientData, *req.viewSettings, floor_i16);
  }

  if (search_target_pulse_overlay_) {
    search_target_pulse_overlay_->render(
        req.drawList, *req.camera, req.map, req.clientData, req.spriteManager,
        floor_i16, req.mapMutationEpoch, req.searchPulseTarget,
        req.viewSettings, req.brushRegistry, req.animTicks);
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

void OverlayManager::setParityValidator(
    const Services::MapParityValidator *validator) noexcept {
  if (parity_warning_overlay_) {
    parity_warning_overlay_->setValidator(validator);
  }
}

const Services::MapParityValidator *
OverlayManager::getParityValidator() const noexcept {
  return parity_warning_overlay_ ? parity_warning_overlay_->getValidator()
                                 : nullptr;
}

void OverlayManager::bindSelectionService(
    Services::Selection::SelectionService *service) {
  selection_observer_.reset(selection_overlay_ ? service : nullptr);
}

void OverlayManager::setSelectionProvider(
    const Rendering::ISelectionDataProvider *provider) {
  if (overlay_renderer_) {
    overlay_renderer_->setSelectionProvider(provider);
  }
}

} // namespace MapEditor::Presentation
