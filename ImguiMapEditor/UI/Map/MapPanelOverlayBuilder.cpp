#include "UI/Map/MapPanelOverlayBuilder.h"

#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/IEditorSessionView.h"
#include "Core/RenderLodPolicy.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "UI/Map/MapPanelInput.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Map/Tools/CanvasCursorPresenter.h"
#include "UI/Map/Tools/CanvasToolRouter.h"
#include <imgui.h>

namespace MapEditor::UI {

uint32_t MapPanelOverlayBuilder::resolveActiveHouseId(
    Brushes::BrushController *brush_controller) {
  if (!brush_controller) {
    return 0u;
  }
  const auto *brush = brush_controller->getCurrentBrush();
  if (!brush) {
    return 0u;
  }
  if (brush->getType() == Brushes::BrushType::House &&
      brush_controller->getHouseBrush()) {
    return brush_controller->getHouseBrush()->getHouseId();
  }
  if (brush->getType() == Brushes::BrushType::HouseExit &&
      brush_controller->getHouseExitBrush()) {
    return brush_controller->getHouseExitBrush()->getHouseId();
  }
  return 0u;
}

SelectionOverlayRequest MapPanelOverlayBuilder::buildSelectionOverlayRequest(
    const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
    const Domain::ChunkedMap *map, const Rendering::AnimationTicks *anim_ticks,
    const glm::vec2 &mouse_pos, bool is_camera_moving) {
  return SelectionOverlayRequest{
      .drawList = draw_list,
      .camera = ctx.camera,
      .showGrid =
          ctx.view_settings ? ctx.view_settings->show_grid : true,
      .showAllFloors =
          ctx.view_settings ? ctx.view_settings->show_all_floors : true,
      .floorVisibilityMode =
          ctx.view_settings ? ctx.view_settings->floor_visibility_mode
                            : Core::FloorVisibilityMode::ClientVisible,
      .selectionProvider = ctx.selection_provider,
      .selectionSettings = ctx.selection_settings,
      .highlightSettings = ctx.highlight_settings,
      .map = map,
      .clientData = ctx.renderer ? ctx.renderer->getClientData() : nullptr,
      .spriteManager =
          ctx.renderer ? ctx.renderer->getSpriteManager() : nullptr,
      .viewSettings = ctx.view_settings,
      .brushRegistry = ctx.brush_controller
                           ? ctx.brush_controller->getBrushRegistry()
                           : nullptr,
      .animTicks = anim_ticks,
      .mapMutationEpoch =
          ctx.session ? ctx.session->getMapMutationEpoch() : 0u,
      .isCameraMoving = is_camera_moving,
      .magicWandPreview =
          ctx.input_controller ? ctx.input_controller->getMagicWandPreview()
                               : nullptr,
      .bucketPreview = ctx.input_controller
                           ? ctx.input_controller->getBucketPreview()
                           : nullptr,
      .hoverTarget = ctx.input_controller
                         ? &ctx.input_controller->getHoverTarget()
                         : nullptr,
      .mousePos = mouse_pos,
      .showDragBox = ctx.input && ctx.input->isDragSelecting() &&
                     ctx.input->shouldShowBoxOverlay(),
      .dragStartScreen =
          ctx.input ? ctx.input->getDragStartScreen() : glm::vec2{0.0f, 0.0f},
      .dragBoxMode = ctx.input
                         ? ctx.input->getActiveBoxMode()
                         : Services::Selection::SelectionOperationMode::Replace,
      .showLasso = ctx.input && ctx.input->shouldShowLassoOverlay(),
      .lassoPoints = ctx.input ? &ctx.input->getLassoPoints() : nullptr,
      .lassoCurrentMouse =
          ctx.input ? ctx.input->getCurrentMousePos() : glm::vec2{0.0f, 0.0f},
      .lassoMode = ctx.input
                       ? ctx.input->getActiveLassoMode()
                       : Services::Selection::SelectionOperationMode::Replace,
      .lassoShowHandles = ctx.input && !ctx.input->isLassoFreehand(),
  };
}

WorldOverlayRequest MapPanelOverlayBuilder::buildWorldOverlayRequest(
    const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
    Domain::ChunkedMap *map, Rendering::RenderState &state,
    const Rendering::AnimationTicks *anim_ticks,
    const Domain::ITileOverrideProvider *effective_overrides) {
  const bool is_zone_brush_active =
      ctx.brush_controller && ctx.brush_controller->getCurrentBrush() &&
      ctx.brush_controller->getCurrentBrush()->getType() ==
          Brushes::BrushType::Zone;
  const uint16_t live_zone_id =
      (is_zone_brush_active && ctx.brush_controller->getZoneBrush())
          ? ctx.brush_controller->getZoneBrush()->getZoneId()
          : uint16_t{0};

  return WorldOverlayRequest{
      .drawList = draw_list,
      .camera = ctx.camera,
      .map = map,
      .clientData = ctx.renderer ? ctx.renderer->getClientData() : nullptr,
      .spriteManager =
          ctx.renderer ? ctx.renderer->getSpriteManager() : nullptr,
      .overlaySpriteCache =
          ctx.renderer ? ctx.renderer->getOverlaySpriteCache() : nullptr,
      .viewSettings = ctx.view_settings,
      .overlayCollector = &state.overlay_collector,
      .brushRegistry = ctx.brush_controller
                           ? ctx.brush_controller->getBrushRegistry()
                           : nullptr,
      .searchPulseTarget =
          ctx.session ? &ctx.session->getSearchPulseTarget() : nullptr,
      .animTicks = anim_ticks,
      .highlightSettings = ctx.highlight_settings,
      .tileOverrides = effective_overrides,
      .mapMutationEpoch =
          ctx.session ? ctx.session->getMapMutationEpoch() : 0u,
      .activeHouseId = ctx.active_house_id,
      .activeZoneId = live_zone_id,
      .isZoneBrushActive = is_zone_brush_active,
  };
}

PreviewOverlayRequest MapPanelOverlayBuilder::buildPreviewOverlayRequest(
    const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
    const Domain::ChunkedMap *map, const Rendering::AnimationTicks *anim_ticks,
    const Services::Preview::PreviewTileOverrideProvider *preview_overrides,
    const Domain::ITileOverrideProvider *effective_overrides) {
  auto &preview_service = ctx.session->getPreviewService();
  auto &stroke_tracker = preview_service.getActiveStrokeTracker();
  const auto &frame_ctx = preview_service.getFrameContext();
  const bool modern_active_non_erase_stroke =
      ctx.highlight_settings &&
      ctx.highlight_settings->mode == Core::HighlightMode::Modern &&
      stroke_tracker.isActive() && stroke_tracker.hasChanges() &&
      !stroke_tracker.isEraseStroke();
  if (!modern_active_non_erase_stroke) {
    preview_service.prepareFootprint();
  }
  const auto footprint_mask =
      modern_active_non_erase_stroke
          ? std::optional<Services::Preview::PreviewFootprintMaskView>{}
          : preview_service.getFootprintMask();
  const bool skip_hover_tiles =
      modern_active_non_erase_stroke ||
      (frame_ctx.detail_tier == Core::PreviewDetailTier::FootprintMaskLod &&
       footprint_mask.has_value());
  if (!skip_hover_tiles) {
    preview_service.prepare();
  }
  return PreviewOverlayRequest{
      .drawList = draw_list,
      .clientData = ctx.renderer ? ctx.renderer->getClientData() : nullptr,
      .spriteManager =
          ctx.renderer ? ctx.renderer->getSpriteManager() : nullptr,
      .spriteCache =
          ctx.renderer ? ctx.renderer->getOverlaySpriteCache() : nullptr,
      .tiles = skip_hover_tiles ? nullptr : &preview_service.getPreviewTiles(),
      .anchorWorldPos = preview_service.getAnchorPosition(),
      .cameraPos = ctx.camera->getCameraPosition(),
      .viewportPos = ctx.camera->getViewportPos(),
      .viewportSize = ctx.camera->getViewportSize(),
      .zoom = ctx.camera->getZoom(),
      .style = preview_service.getStyle(),
      .map = map,
      .animTicks = anim_ticks,
      .animateItems = ctx.view_settings->animate_items,
      .animateCreatures = ctx.view_settings->animate_creatures,
      .showSpecialTiles = ctx.view_settings->show_special_tiles,
      .showAllFloors = ctx.view_settings->show_all_floors,
      .floorVisibilityMode = ctx.view_settings->floor_visibility_mode,
      .currentFloor = ctx.camera->getCurrentFloor(),
      .previewRevision = preview_service.getContentRevision(),
      .providerId = preview_service.getProviderGeneration(),
      .highlightSettings = ctx.highlight_settings,
      .viewSettings = ctx.view_settings,
      .mapMutationEpoch = ctx.session->getMapMutationEpoch(),
      .previewTileOverrides = preview_overrides,
      .effectiveTileOverrides = effective_overrides,
      .activeStrokeTracker = &preview_service.getActiveStrokeTracker(),
      .isPasteOrDrag = preview_service.isPasteOrDragPreview(),
      .anchorInvariantRigid = preview_service.isAnchorInvariantRigid(),
      .detailTier = frame_ctx.detail_tier,
      .footprintMask = footprint_mask,
  };
}

StatusOverlayRequest MapPanelOverlayBuilder::buildStatusOverlayRequest(
    const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
    bool show_cursor_in_status) {
  size_t selection_count = 0u;
  size_t unique_tile_count = 0u;
  if (ctx.session) {
    const auto &sel = ctx.session->getSelectionService();
    selection_count = sel.size();
    unique_tile_count = sel.getUniqueTileCount();
  }
  return StatusOverlayRequest{
      .drawList = draw_list,
      .camera = ctx.camera,
      .selectionCount = selection_count,
      .showCursorInStatus = show_cursor_in_status,
      .framerate = ImGui::GetIO().Framerate,
      .uniqueTileCount = unique_tile_count,
  };
}

bool MapPanelOverlayBuilder::presentCanvasCursor(
    const MapPanelOverlayBuildContext &ctx, ImDrawList *draw_list,
    Domain::ChunkedMap *map, IMapOverlayHost *overlay_host,
    const Core::ActiveCanvasToolState &tool_state, const glm::vec2 &mouse_pos,
    const CanvasCursorState &cursor_state) {
  if (cursor_state.teleport_picking) {
    const bool hovering_canvas =
        cursor_state.is_hovered && !cursor_state.any_popup_open;
    const bool panning = ctx.input && ctx.input->isPanning();
    if (panning) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (hovering_canvas && overlay_host) {
      overlay_host->renderTeleportPickOverlay(TeleportPickOverlayRequest{
          .drawList = draw_list,
          .camera = ctx.camera,
          .map = map,
          .mousePos = mouse_pos,
      });
    }
    return hovering_canvas && !panning;
  }

  const auto cursor_spec = Tools::resolveCursorSpec(
      tool_state, ctx.brush_controller, cursor_state.is_hovered,
      cursor_state.brush_stroke_active);
  const uint16_t swatch_id =
      (cursor_spec.has_value() &&
       cursor_spec->kind == Core::CanvasCursorKind::Bucket &&
       ctx.brush_controller &&
       ctx.brush_controller->canUseBucketForCurrentBrush() &&
       ctx.brush_controller->getCurrentBrush())
          ? ctx.brush_controller->getCurrentBrush()->getPreviewItemId()
          : uint16_t{0};
  const bool show_cursor_chip =
      !cursor_state.any_popup_open &&
      (cursor_state.is_hovered || cursor_state.brush_stroke_active ||
       tool_state.isPanning || tool_state.isLassoActive);
  Tools::applyCanvasCursor(
      draw_list, mouse_pos, *ctx.camera, overlay_host, cursor_spec,
      show_cursor_chip, ctx.renderer ? ctx.renderer->getClientData() : nullptr,
      ctx.renderer ? ctx.renderer->getOverlaySpriteCache() : nullptr,
      swatch_id);
  return false;
}

} // namespace MapEditor::UI
