#include "MapPanel.h"

#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Presentation/Overlays/DoorIndicatorOverlay.h"
#include "Presentation/Overlays/GridOverlay.h"
#include "Presentation/Overlays/HouseOverlay.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Presentation/Overlays/OverlayRenderer.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Presentation/Overlays/StatusOverlay.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Preview/DragPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/Tools/CanvasCursorPresenter.h"
#include "UI/Map/Tools/CanvasToolRouter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>

namespace MapEditor::UI {

namespace {

void renderBucketPreviewOverlay(
    ImDrawList *draw_list, const MapViewCamera &camera,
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

MapPanel::MapPanel() {
  overlay_manager_ = std::make_unique<Rendering::OverlayManager>();
}

void MapPanel::resetInputState() {
  if (drag_preview_active_ && session_) {
    session_->getPreviewService().clearPreview();
  }
  drag_preview_active_ = false;
  input_.reset(input_controller_, session_);
}

void MapPanel::setEditorSession(Core::IEditorSessionView *session) {
  if (session_ != session) {
    resetInputState();
    if (overlay_manager_) {
      overlay_manager_->getDoorIndicatorOverlay().clearCache();
    }
  }
  session_ = session;
  selection_adapter_.setService(
      session ? &session->getSelectionService() : nullptr);
  if (!session_ && overlay_manager_) {
    overlay_manager_->getStatusOverlay().clearBounds();
  }
  if (overlay_manager_) {
    overlay_manager_->bindSelectionService(
        session ? &session->getSelectionService() : nullptr);
    overlay_manager_->setSelectionProvider(
        session ? &selection_adapter_ : nullptr);
  }
}

void MapPanel::render(Domain::ChunkedMap *map, Rendering::RenderState &state,
                      Rendering::MapRenderer *renderer) {
  renderInternal(map, state, renderer);
}

void MapPanel::render(Domain::ChunkedMap *map, Rendering::RenderState &state,
                      Rendering::MapRenderer *renderer,
                      const Rendering::AnimationTicks *anim_ticks) {
  renderInternal(map, state, renderer, anim_ticks);
}

MapPanel::FrameCapture MapPanel::captureCanvasFrame(float x, float y, float w,
                                                    float h) {
  camera_.setViewport(glm::vec2(x, y), glm::vec2(w, h));

  // Canvas capture via InvisibleButton (allows StatusOverlay overlap, blocks
  // click-through from Lighting toolbar and popups, and keeps mouse capture
  // across viewport boundaries during drag/pan/box/lasso).
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##MapCanvas", ImVec2(w, h),
                         ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonRight |
                             ImGuiButtonFlags_MouseButtonMiddle |
                             ImGuiButtonFlags_AllowOverlap);
  const ImGuiID canvas_id = ImGui::GetItemID();

  const ImGuiIO &io = ImGui::GetIO();
  FrameCapture frame;
  frame.mouse_pos = glm::vec2(io.MousePos.x, io.MousePos.y);
  frame.any_popup_open = ImGui::IsPopupOpen(
      "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
  const bool window_hovered_for_overlay =
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
  frame.over_status_overlay =
      !frame.any_popup_open && window_hovered_for_overlay && overlay_manager_ &&
      overlay_manager_->getStatusOverlay().isPointOverOverlay(frame.mouse_pos);
  const bool canvas_hovered_raw = ImGui::IsItemHovered() && !frame.any_popup_open;
  frame.canvas_active = ImGui::IsItemActive();

  is_hovered_ = canvas_hovered_raw && !frame.over_status_overlay;
  is_focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

  // Prevent Dear ImGui from hijacking Tab / Alt for UI navigation while using map
  if (!frame.any_popup_open && !io.WantTextInput &&
      (is_focused_ || is_hovered_ || input_.hasActiveInteraction()) &&
      ImGui::TestKeyOwner(ImGuiKey_Tab, canvas_id)) {
    ImGui::SetKeyOwner(ImGuiKey_Tab, canvas_id);
  }
  const bool alt_claimed =
      !frame.any_popup_open && !io.WantTextInput &&
      (input_.isLassoActive() ||
       ((brush_controller_ && brush_controller_->hasBrush()) &&
        (is_hovered_ || input_.isDragSelecting())));
  if (alt_claimed) {
    ImGui::SetKeyOwner(ImGuiKey_LeftAlt, canvas_id);
    ImGui::SetKeyOwner(ImGuiKey_RightAlt, canvas_id);
  }

  return frame;
}

void MapPanel::handleFrameInput(const FrameCapture &frame,
                                const Rendering::AnimationTicks *anim_ticks,
                                Core::ActiveCanvasToolState &out_tool_state,
                                bool &out_tab_preview_active) {
  const ImGuiIO &io = ImGui::GetIO();
  const int64_t anim_item_ms = anim_ticks ? anim_ticks->global_ms : 0;
  const int64_t anim_creature_ms = anim_ticks ? anim_ticks->creature_ms : 0;
  if (input_controller_ && anim_ticks) {
    input_controller_->setAnimationTime(anim_item_ms, anim_creature_ms);
  }

  input_.syncToolShortcuts(session_, selection_settings_, is_hovered_,
                           is_focused_, frame.any_popup_open);

  const bool active_gesture =
      input_.isPanning() || input_.isDragSelecting() || input_.isLassoActive();
  const bool wand_active = input_.isMagicWandInputActive(selection_settings_);
  const bool item_dragging =
      input_.shouldShowDragPreview() && !input_.dragStartedWithBrush();
  const bool box_selecting =
      input_.isDragSelecting() && input_.shouldShowBoxOverlay();
  out_tool_state =
      mode_coordinator_
          ? mode_coordinator_->resolveState(Core::CanvasFrameInput{
                .isHovered = is_hovered_,
                .wantTextInput = io.WantTextInput,
                .appFocusLost = io.AppFocusLost,
                .magicWandInputActive = wand_active,
                .hasActiveGesture = active_gesture,
                .isPanning = input_.isPanning(),
                .isLassoActive = input_.isLassoActive(),
                .isItemDragging = item_dragging,
                .isBoxSelecting = box_selecting,
            })
          : Core::ActiveCanvasToolState{};

  if (is_hovered_ || frame.canvas_active || is_focused_ ||
      input_.hasActiveInteraction() ||
      (!frame.any_popup_open && out_tool_state.isPasteActive())) {
    input_.handleInput(camera_, session_, input_controller_, selection_settings_,
                       is_hovered_, is_focused_, anim_item_ms);
  }

  out_tab_preview_active =
      input_controller_ && session_ && out_tool_state.isMagicWandActive();
  const bool bucket_preview_active =
      input_controller_ && session_ && !out_tab_preview_active &&
      out_tool_state.isBucketActive() && !frame.any_popup_open && is_hovered_ &&
      brush_controller_ && brush_controller_->canUseBucketForCurrentBrush();

  if (!input_controller_) {
    return;
  }

  const bool has_brush = brush_controller_ && brush_controller_->hasBrush();
  const Domain::Position tile_pos = camera_.screenToTile(frame.mouse_pos);
  const glm::vec2 pixel_offset =
      (frame.mouse_pos - camera_.tileToScreen(tile_pos)) / camera_.getZoom();
  if (out_tab_preview_active) {
    input_controller_->clearBucketPreview();
    input_controller_->setGpuSilhouetteEnabled(
        overlay_manager_ &&
        overlay_manager_->getSelectionOverlay().isGpuSilhouetteAvailable());
    input_controller_->updateMagicWandPreview(
        camera_, tile_pos, pixel_offset, io.KeyCtrl, session_, anim_item_ms);
    input_controller_->clearHoverTarget();
  } else if (bucket_preview_active) {
    input_controller_->clearMagicWandPreview();
    input_controller_->clearHoverTarget();
    input_controller_->setGpuSilhouetteEnabled(
        overlay_manager_ &&
        overlay_manager_->getSelectionOverlay().isGpuSilhouetteAvailable());
    const uint32_t eff_mods =
        brush_controller_->resolveEffectiveBucketModifiers(
            MapPanelInput::readBrushModifiers(io));
    input_controller_->updateBucketPreview(
        camera_, tile_pos, (eff_mods & Brushes::Modifiers::Shift) != 0,
        (eff_mods & Brushes::Modifiers::Ctrl) != 0, session_, anim_item_ms,
        anim_creature_ms, pixel_offset);
  } else {
    input_controller_->clearMagicWandPreview();
    input_controller_->clearBucketPreview();
    const bool can_hover_pick =
        session_ && selection_settings_ &&
        selection_settings_->hover_highlight && is_hovered_ && !has_brush &&
        !input_.hasActiveInteraction() && !out_tool_state.isPasteActive();
    if (can_hover_pick) {
      input_controller_->updateHoverTarget(tile_pos, pixel_offset, session_,
                                           camera_.getZoom(), anim_item_ms);
    } else {
      input_controller_->clearHoverTarget();
    }
  }
}

void MapPanel::syncCameraSettings() {
  if (view_settings_) {
    view_settings_->zoom = camera_.getZoom();
    view_settings_->current_floor = camera_.getCurrentFloor();
    view_settings_->camera_x = camera_.getCameraPosition().x;
    view_settings_->camera_y = camera_.getCameraPosition().y;
  }
  if (session_) {
    auto &vs = session_->getViewState();
    vs.zoom = camera_.getZoom();
    vs.current_floor = camera_.getCurrentFloor();
    vs.camera_x = camera_.getCameraPosition().x;
    vs.camera_y = camera_.getCameraPosition().y;
  }
}

uint32_t MapPanel::resolveActiveHouseId() const {
  if (!brush_controller_) {
    return 0;
  }
  const auto *brush = brush_controller_->getCurrentBrush();
  if (!brush) {
    return 0;
  }
  if (brush->getType() == Brushes::BrushType::House &&
      brush_controller_->getHouseBrush()) {
    return brush_controller_->getHouseBrush()->getHouseId();
  }
  if (brush->getType() == Brushes::BrushType::HouseExit &&
      brush_controller_->getHouseExitBrush()) {
    return brush_controller_->getHouseExitBrush()->getHouseId();
  }
  return 0;
}

void MapPanel::renderCanvas(
    Domain::ChunkedMap *map, Rendering::RenderState &state,
    Rendering::MapRenderer *renderer,
    const Rendering::AnimationTicks *anim_ticks,
    const Rendering::ISelectionDataProvider *selection_provider,
    uint32_t active_house_id) {
  if (!map || !renderer) {
    renderBackground();
    return;
  }

  renderer->setCameraPosition(camera_.getCameraPosition().x,
                              camera_.getCameraPosition().y);
  renderer->setSelectionProvider(selection_provider);
  renderer->setCurrentHouseId(active_house_id);
  const bool is_lod_active = Rendering::LODPolicy::isLodActive(camera_.getZoom());
  renderer->setLODMode(is_lod_active);
  if (overlay_manager_) {
    overlay_manager_->setLODMode(is_lod_active);
  }
  renderer->render(*map, state, static_cast<int>(camera_.getViewportSize().x),
                   static_cast<int>(camera_.getViewportSize().y),
                   anim_ticks ? *anim_ticks : Rendering::AnimationTicks{});
  if (uint32_t tex_id = renderer->getTextureId(); tex_id != 0) {
    ImGui::SetCursorScreenPos(
        ImVec2(camera_.getViewportPos().x, camera_.getViewportPos().y));
    ImGui::Image(
        static_cast<ImTextureID>(static_cast<uintptr_t>(tex_id)),
        ImVec2(camera_.getViewportSize().x, camera_.getViewportSize().y),
        ImVec2(0, 1), ImVec2(1, 0));
  }
}

void MapPanel::renderSelectionOverlays(
    ImDrawList *draw_list,
    const Rendering::ISelectionDataProvider *selection_provider,
    const glm::vec2 &mouse_pos) {
  if (!overlay_manager_) {
    return;
  }

  const bool grid_visible =
      view_settings_ ? view_settings_->show_grid : show_grid_;
  if (grid_visible) {
    overlay_manager_->getGridOverlay().render(
        draw_list, camera_.getCameraPosition(), camera_.getViewportPos(),
        camera_.getViewportSize(), camera_.getZoom());
  }

  auto &selection_overlay = overlay_manager_->getSelectionOverlay();
  const bool show_all_floors =
      view_settings_ ? view_settings_->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      view_settings_ ? view_settings_->floor_visibility_mode
                     : Core::FloorVisibilityMode::ClientVisible;

  if (selection_provider && !selection_provider->isEmpty()) {
    selection_overlay.render(draw_list, camera_, selection_provider,
                             show_all_floors, vis_mode);
  }

  const auto &hc_outline =
      selection_settings_
          ? selection_settings_->hover_highlight_color
          : Domain::SelectionSettings::kDefaultHoverHighlightColor;
  const ImU32 hover_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(hc_outline[0], hc_outline[1], hc_outline[2], hc_outline[3]));
  ImU32 hatch_col = 0;
  if (selection_settings_ && selection_settings_->hover_highlight_hatch) {
    const auto &hc = selection_settings_->hover_highlight_hatch_sync_color
                         ? selection_settings_->hover_highlight_color
                         : selection_settings_->hover_highlight_hatch_color;
    const float hatch_a =
        static_cast<float>(std::clamp(
            selection_settings_->hover_highlight_hatch_opacity, 5, 60)) /
        100.0f;
    hatch_col =
        ImGui::ColorConvertFloat4ToU32(ImVec4(hc[0], hc[1], hc[2], hatch_a));
  }

  if (input_controller_) {
    if (const auto *wand_preview = input_controller_->getMagicWandPreview();
        wand_preview && wand_preview->valid) {
      selection_overlay.renderMagicWandPreview(
          draw_list, camera_, *wand_preview, mouse_pos, hover_col, hatch_col);
    } else if (const auto *bucket_pv = input_controller_->getBucketPreview();
               bucket_pv && bucket_pv->valid) {
      renderBucketPreviewOverlay(draw_list, camera_, selection_overlay,
                                 *bucket_pv, selection_settings_);
    }
  }

  if (selection_settings_ && selection_settings_->hover_highlight &&
      input_controller_ && input_controller_->getHoverTarget().isValid()) {
    selection_overlay.renderHoverTarget(draw_list, camera_,
                                        input_controller_->getHoverTarget(),
                                        hover_col, hatch_col);
  }

  if (input_.isDragSelecting() && input_.shouldShowBoxOverlay()) {
    const auto box_mode = input_.getActiveBoxMode();
    selection_overlay.renderDragBox(draw_list, input_.getDragStartScreen(),
                                    mouse_pos, box_mode);
    selection_overlay.renderDragDimensions(
        draw_list, input_.getDragStartScreen(), mouse_pos, camera_, box_mode);
  }

  if (input_.shouldShowLassoOverlay()) {
    const auto &points = input_.getLassoPoints();
    if (!points.empty()) {
      selection_overlay.renderLassoOverlay(
          draw_list, points, input_.getCurrentMousePos(),
          input_.getActiveLassoMode(), !input_.isLassoFreehand());
    }
  }
}

void MapPanel::renderWorldOverlays(
    ImDrawList *draw_list, Domain::ChunkedMap *map,
    Rendering::RenderState &state, Rendering::MapRenderer *renderer,
    const Rendering::AnimationTicks *anim_ticks,
    const Rendering::ISelectionDataProvider *selection_provider,
    uint32_t active_house_id, const FrameCapture &frame,
    const Core::ActiveCanvasToolState &tool_state, bool tab_preview_active) {
  if (!map || !overlay_manager_ || !view_settings_) {
    return;
  }

  overlay_manager_->setSelectionProvider(selection_provider);
  overlay_manager_->getOverlayRenderer().render(
      map, renderer ? renderer->getClientData() : nullptr,
      renderer ? renderer->getSpriteManager() : nullptr,
      renderer ? renderer->getOverlaySpriteCache() : nullptr, *view_settings_,
      camera_.getViewportPos(), camera_.getViewportSize(),
      camera_.getCameraPosition(), camera_.getZoom(), camera_.getCurrentFloor(),
      &state.overlay_collector);

  overlay_manager_->getTileFlagOverlay().render(
      draw_list, camera_, map, camera_.getCurrentFloor(),
      view_settings_->show_special_tiles && !view_settings_->show_as_minimap,
      view_settings_->show_zone_borders, view_settings_->always_show_zones);

  overlay_manager_->getHouseOverlay().render(
      draw_list, camera_, map, camera_.getCurrentFloor(),
      view_settings_->show_houses, view_settings_->show_as_minimap,
      active_house_id);

  overlay_manager_->getDoorIndicatorOverlay().render(
      draw_list, camera_, map, renderer ? renderer->getClientData() : nullptr,
      brush_controller_ ? brush_controller_->getBrushRegistry() : nullptr,
      camera_.getCurrentFloor(), view_settings_->highlight_locked_doors,
      view_settings_->show_as_minimap);

  const bool is_zone_brush_active =
      brush_controller_ && brush_controller_->getCurrentBrush() &&
      brush_controller_->getCurrentBrush()->getType() ==
          Brushes::BrushType::Zone;
  auto &zone_overlay = overlay_manager_->getZoneOverlay();
  const uint16_t live_zone_id =
      (is_zone_brush_active && brush_controller_->getZoneBrush())
          ? brush_controller_->getZoneBrush()->getZoneId()
          : 0;
  zone_overlay.setActiveZoneId(live_zone_id);
  const bool draw_zones = Rendering::ZoneOverlay::shouldRender(
      map->getFormatProfile().hasZones(), view_settings_->show_zones,
      is_zone_brush_active, view_settings_->show_as_minimap, camera_.getZoom());
  zone_overlay.render(draw_list, camera_, map, camera_.getCurrentFloor(),
                      draw_zones, view_settings_->show_zone_borders);

  if (input_.shouldShowDragPreview() && session_ &&
      !input_.dragStartedWithBrush()) {
    auto &preview_service = session_->getPreviewService();
    if (!drag_preview_active_) {
      preview_service.setProvider(
          std::make_unique<Services::Preview::DragPreviewProvider>(
              session_->getSelectionService(), map, input_.getDragStartTile()));
      drag_preview_active_ = true;
    }
    preview_service.updateCursor(camera_.screenToTile(frame.mouse_pos));
  } else if (drag_preview_active_) {
    if (session_) {
      session_->getPreviewService().clearPreview();
    }
    drag_preview_active_ = false;
  }

  const bool brush_stroke_active =
      input_.isDragSelecting() && input_.dragStartedWithBrush() &&
      !frame.any_popup_open;
  const bool show_preview =
      session_ && session_->getPreviewService().hasPreview() &&
      !frame.any_popup_open &&
      (is_hovered_ || drag_preview_active_ || brush_stroke_active) &&
      !tab_preview_active;
  if (show_preview) {
    renderPreviewOverlay(draw_list, map, renderer, anim_ticks, frame.mouse_pos);
  }

  const auto cursor_spec = Tools::resolveCursorSpec(
      tool_state, brush_controller_, is_hovered_, brush_stroke_active);
  const uint16_t swatch_id =
      (cursor_spec.has_value() &&
       cursor_spec->kind == Core::CanvasCursorKind::Bucket &&
       brush_controller_ &&
       brush_controller_->canUseBucketForCurrentBrush() &&
       brush_controller_->getCurrentBrush())
          ? brush_controller_->getCurrentBrush()->getPreviewItemId()
          : uint16_t{0};
  const bool show_cursor_chip =
      !frame.any_popup_open && (is_hovered_ || brush_stroke_active ||
                                tool_state.isPanning || tool_state.isLassoActive);
  Tools::applyCanvasCursor(
      draw_list, frame.mouse_pos, camera_,
      &overlay_manager_->getSelectionOverlay(), cursor_spec, show_cursor_chip,
      renderer ? renderer->getClientData() : nullptr,
      renderer ? renderer->getOverlaySpriteCache() : nullptr, swatch_id);
}

void MapPanel::renderInternal(Domain::ChunkedMap *map,
                              Rendering::RenderState &state,
                              Rendering::MapRenderer *renderer,
                              const Rendering::AnimationTicks *anim_ticks) {
  const ImVec2 cursor_pos = ImGui::GetCursorScreenPos();
  const ImVec2 avail_size = ImGui::GetContentRegionAvail();

  const float x = std::floor(cursor_pos.x);
  const float y = std::floor(cursor_pos.y);
  const float w = std::max(1.0f, std::floor(avail_size.x));
  const float h = std::max(1.0f, std::floor(avail_size.y));

  const FrameCapture frame = captureCanvasFrame(x, y, w, h);

  Core::ActiveCanvasToolState tool_state{};
  bool tab_preview_active = false;
  handleFrameInput(frame, anim_ticks, tool_state, tab_preview_active);
  syncCameraSettings();

  const Rendering::ISelectionDataProvider *selection_provider =
      session_ ? &selection_adapter_ : nullptr;
  const uint32_t active_house_id = resolveActiveHouseId();

  renderCanvas(map, state, renderer, anim_ticks, selection_provider,
               active_house_id);

  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  draw_list->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
  renderSelectionOverlays(draw_list, selection_provider, frame.mouse_pos);
  renderWorldOverlays(draw_list, map, state, renderer, anim_ticks,
                      selection_provider, active_house_id, frame, tool_state,
                      tab_preview_active);
  draw_list->PopClipRect();

  renderOverlay(is_hovered_ ||
                (frame.over_status_overlay && !frame.any_popup_open));
}

void MapPanel::renderBackground() {
  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  const glm::vec2 pos = camera_.getViewportPos();
  const glm::vec2 size = camera_.getViewportSize();

  draw_list->AddRectFilled(ImVec2(pos.x, pos.y),
                           ImVec2(pos.x + size.x, pos.y + size.y),
                           Config::Colors::MAP_BACKGROUND);
}

void MapPanel::renderOverlay(bool show_cursor_in_status) {
  if (!overlay_manager_) {
    return;
  }
  ImDrawList *draw_list = ImGui::GetWindowDrawList();

  size_t selection_count = 0;
  size_t unique_tile_count = 0;
  if (session_) {
    const auto &sel = session_->getSelectionService();
    selection_count = sel.size();
    unique_tile_count = sel.getUniqueTileCount();
  }
  overlay_manager_->getStatusOverlay().render(
      draw_list, camera_, selection_count, show_cursor_in_status,
      ImGui::GetIO().Framerate, unique_tile_count);
}

void MapPanel::renderPreviewOverlay(ImDrawList *draw_list,
                                    const Domain::ChunkedMap *map,
                                    Rendering::MapRenderer *renderer,
                                    const Rendering::AnimationTicks *anim_ticks,
                                    const glm::vec2 &mouse_pos) {
  if (!session_ || !overlay_manager_ || !view_settings_) {
    return;
  }
  const Domain::Position mouse_tile = camera_.screenToTile(mouse_pos);
  const float floor_offset = Rendering::FloorIterator::getFloorOffset(
      camera_.getCurrentFloor(), camera_.getCurrentFloor());
  const float offset_tiles = floor_offset / Config::Rendering::TILE_SIZE;
  glm::vec2 local = mouse_pos - camera_.getViewportPos() -
                    camera_.getViewportSize() * 0.5f;
  local /= (Config::Rendering::TILE_SIZE * camera_.getZoom());
  const float world_x = camera_.getCameraPosition().x + local.x + offset_tiles;
  const float world_y = camera_.getCameraPosition().y + local.y + offset_tiles;
  const float frac_x = world_x - std::floor(world_x);
  const float frac_y = world_y - std::floor(world_y);

  auto &preview_service = session_->getPreviewService();
  const ImGuiIO &io = ImGui::GetIO();
  uint32_t preview_modifiers = 0;
  if (brush_controller_ && brush_controller_->isGeometricDragActive()) {
    preview_modifiers = brush_controller_->getLatchedStrokeModifiers();
  } else {
    preview_modifiers = MapPanelInput::readBrushModifiers(io);
  }
  preview_service.updateModifiers(preview_modifiers);
  preview_service.updateCursor(mouse_tile);
  preview_service.updateFractional(frac_x, frac_y);

  const auto &preview_tiles = preview_service.getPreviewTiles();
  const uint64_t preview_rev = preview_service.getContentRevision();
  auto &preview_overlay = overlay_manager_->getPreviewOverlay();
  preview_overlay.setShowSpecialTiles(view_settings_->show_special_tiles);
  preview_overlay.setShowAllFloors(view_settings_->show_all_floors);
  preview_overlay.setFloorVisibilityMode(view_settings_->floor_visibility_mode);

  preview_overlay.render(Presentation::PreviewRenderRequest{
      .drawList = draw_list,
      .clientData = renderer ? renderer->getClientData() : nullptr,
      .spriteManager = renderer ? renderer->getSpriteManager() : nullptr,
      .spriteCache = renderer ? renderer->getOverlaySpriteCache() : nullptr,
      .tiles = &preview_tiles,
      .anchorWorldPos = preview_service.getAnchorPosition(),
      .cameraPos = camera_.getCameraPosition(),
      .viewportPos = camera_.getViewportPos(),
      .viewportSize = camera_.getViewportSize(),
      .zoom = camera_.getZoom(),
      .style = preview_service.getStyle(),
      .map = map,
      .animTicks = anim_ticks,
      .animateItems = view_settings_->animate_items,
      .animateCreatures = view_settings_->animate_creatures,
      .currentFloor = camera_.getCurrentFloor(),
      .previewRevision = preview_rev,
      .providerId = preview_service.getProviderGeneration(),
  });
}

} // namespace MapEditor::UI
