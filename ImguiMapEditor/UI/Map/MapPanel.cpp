#include "MapPanel.h"

#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Preview/DragPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/Tools/CanvasCursorPresenter.h"
#include "UI/Map/Tools/CanvasToolRouter.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <utility>

namespace MapEditor::UI {

namespace {

class ScopedRendererTileOverrides {
public:
  ScopedRendererTileOverrides(
      Rendering::MapRenderer *renderer,
      const Domain::ITileOverrideProvider *provider) noexcept
      : renderer_(renderer) {
    if (renderer_) {
      renderer_->setTileOverrideProvider(provider);
    }
  }
  ~ScopedRendererTileOverrides() noexcept {
    if (renderer_) {
      renderer_->setTileOverrideProvider(nullptr);
    }
  }

  ScopedRendererTileOverrides(const ScopedRendererTileOverrides &) = delete;
  ScopedRendererTileOverrides &
  operator=(const ScopedRendererTileOverrides &) = delete;

private:
  Rendering::MapRenderer *renderer_ = nullptr;
};

} // namespace

MapPanel::MapPanel() = default;

MapPanel::MapPanel(std::unique_ptr<IMapOverlayHost> overlay_host)
    : overlay_host_(std::move(overlay_host)) {}

MapPanel::~MapPanel() = default;

void MapPanel::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  if (overlay_host_) {
    overlay_host_->setTechnicalItemRegistry(tech_items);
  }
}

void MapPanel::setParityValidator(
    const Services::MapParityValidator *validator) noexcept {
  if (overlay_host_) {
    overlay_host_->setParityValidator(validator);
  }
}

void MapPanel::setShaderDirectory(std::filesystem::path shader_directory) {
  if (overlay_host_) {
    overlay_host_->setShaderDirectory(std::move(shader_directory));
  }
}

void MapPanel::setActiveZoneId(uint16_t zone_id) noexcept {
  if (overlay_host_) {
    overlay_host_->setActiveZoneId(zone_id);
  }
}

void MapPanel::setReplacePreview(
    const Domain::Replace::ReplacePreviewSnapshot *snapshot,
    bool hold_before) noexcept {
  replace_preview_ = snapshot;
  replace_preview_hold_before_ = hold_before;
}

void MapPanel::resetInputState() {
  if (drag_preview_active_ && session_) {
    session_->getPreviewService().clearPreview();
  }
  drag_preview_active_ = false;
  input_.reset(input_controller_, session_);
}

void MapPanel::syncToolShortcuts(bool is_hovered, bool is_focused,
                                 bool any_popup_open) {
  input_.syncToolShortcuts(session_, selection_settings_, is_hovered,
                           is_focused, any_popup_open);
}

void MapPanel::setEditorSession(Core::IEditorSessionView *session) {
  const bool session_changed = (session_ != session);
  if (session_changed) {
    resetInputState();
    retained_tile_overrides_.reset();
    if (!session) {
      replace_preview_ = nullptr;
      replace_preview_hold_before_ = false;
    }
  }
  session_ = session;
  selection_adapter_.setService(
      session ? &session->getSelectionService() : nullptr);
  if (overlay_host_) {
    overlay_host_->bindSession(OverlaySessionBinding{
        .selectionService =
            session ? &session->getSelectionService() : nullptr,
        .selectionProvider = session ? &selection_adapter_ : nullptr,
        .clearCaches = session_changed,
    });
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
      !frame.any_popup_open && window_hovered_for_overlay && overlay_host_ &&
      overlay_host_->isPointOverStatusOverlay(frame.mouse_pos);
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

  if (input_controller_->isTeleportPicking()) {
    out_tab_preview_active = false;
    input_controller_->clearMagicWandPreview();
    input_controller_->clearBucketPreview();
    input_controller_->clearHoverTarget();
    return;
  }

  const bool has_brush = brush_controller_ && brush_controller_->hasBrush();
  const Domain::Position tile_pos = camera_.screenToTile(frame.mouse_pos);
  const glm::vec2 pixel_offset =
      (frame.mouse_pos - camera_.tileToScreen(tile_pos)) / camera_.getZoom();
  if (out_tab_preview_active) {
    input_controller_->clearBucketPreview();
    input_controller_->setGpuSilhouetteEnabled(
        overlay_host_ && overlay_host_->isGpuSilhouetteAvailable());
    input_controller_->updateMagicWandPreview(
        camera_, tile_pos, pixel_offset, io.KeyCtrl, session_, anim_item_ms);
    input_controller_->clearHoverTarget();
  } else if (bucket_preview_active) {
    input_controller_->clearMagicWandPreview();
    input_controller_->clearHoverTarget();
    input_controller_->setGpuSilhouetteEnabled(
        overlay_host_ && overlay_host_->isGpuSilhouetteAvailable());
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

void MapPanel::centerOnTile(const Domain::Position &pos) {
  camera_.centerOnTile(pos);
  syncCameraSettings();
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
    state.overlay_collector.clear();
    retained_tile_overrides_.reset();
    renderBackground();
    return;
  }

  renderer->setCameraPosition(camera_.getCameraPosition().x,
                              camera_.getCameraPosition().y);
  renderer->setSelectionProvider(selection_provider);
  renderer->setCurrentHouseId(active_house_id);
  const bool is_lod_active = Rendering::LODPolicy::isLodActive(camera_.getZoom());
  renderer->setLODMode(is_lod_active);
  if (overlay_host_) {
    overlay_host_->setLODMode(is_lod_active);
  }
  const std::shared_ptr<const Domain::ITileOverrideProvider> active_overrides =
      (replace_preview_ && replace_preview_->enabled &&
       !replace_preview_hold_before_)
          ? replace_preview_->tile_overrides
          : nullptr;
  retained_tile_overrides_ = active_overrides;
  {
    ScopedRendererTileOverrides override_guard(renderer,
                                               active_overrides.get());
    renderer->render(*map, state, static_cast<int>(camera_.getViewportSize().x),
                     static_cast<int>(camera_.getViewportSize().y),
                     anim_ticks ? *anim_ticks : Rendering::AnimationTicks{});
  }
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
  if (!overlay_host_) {
    return;
  }

  overlay_host_->renderSelectionOverlays(SelectionOverlayRequest{
      .drawList = draw_list,
      .camera = &camera_,
      .showGrid = view_settings_ ? view_settings_->show_grid : show_grid_,
      .showAllFloors = view_settings_ ? view_settings_->show_all_floors : true,
      .floorVisibilityMode =
          view_settings_ ? view_settings_->floor_visibility_mode
                         : Core::FloorVisibilityMode::ClientVisible,
      .selectionProvider = selection_provider,
      .selectionSettings = selection_settings_,
      .magicWandPreview =
          input_controller_ ? input_controller_->getMagicWandPreview()
                            : nullptr,
      .bucketPreview =
          input_controller_ ? input_controller_->getBucketPreview() : nullptr,
      .hoverTarget =
          input_controller_ ? &input_controller_->getHoverTarget() : nullptr,
      .mousePos = mouse_pos,
      .showDragBox = input_.isDragSelecting() && input_.shouldShowBoxOverlay(),
      .dragStartScreen = input_.getDragStartScreen(),
      .dragBoxMode = input_.getActiveBoxMode(),
      .showLasso = input_.shouldShowLassoOverlay(),
      .lassoPoints = &input_.getLassoPoints(),
      .lassoCurrentMouse = input_.getCurrentMousePos(),
      .lassoMode = input_.getActiveLassoMode(),
      .lassoShowHandles = !input_.isLassoFreehand(),
  });
}

void MapPanel::renderWorldOverlays(
    ImDrawList *draw_list, Domain::ChunkedMap *map,
    Rendering::RenderState &state, Rendering::MapRenderer *renderer,
    const Rendering::AnimationTicks *anim_ticks,
    const Rendering::ISelectionDataProvider *selection_provider,
    uint32_t active_house_id, const FrameCapture &frame,
    const Core::ActiveCanvasToolState &tool_state, bool tab_preview_active) {
  if (!map || !overlay_host_ || !view_settings_) {
    return;
  }

  const bool is_zone_brush_active =
      brush_controller_ && brush_controller_->getCurrentBrush() &&
      brush_controller_->getCurrentBrush()->getType() ==
          Brushes::BrushType::Zone;
  const uint16_t live_zone_id =
      (is_zone_brush_active && brush_controller_->getZoneBrush())
          ? brush_controller_->getZoneBrush()->getZoneId()
          : 0;

  overlay_host_->renderWorldOverlays(WorldOverlayRequest{
      .drawList = draw_list,
      .camera = &camera_,
      .map = map,
      .clientData = renderer ? renderer->getClientData() : nullptr,
      .spriteManager = renderer ? renderer->getSpriteManager() : nullptr,
      .overlaySpriteCache =
          renderer ? renderer->getOverlaySpriteCache() : nullptr,
      .viewSettings = view_settings_,
      .overlayCollector = &state.overlay_collector,
      .selectionProvider = selection_provider,
      .brushRegistry =
          brush_controller_ ? brush_controller_->getBrushRegistry() : nullptr,
      .searchPulseTarget =
          session_ ? &session_->getSearchPulseTarget() : nullptr,
      .animTicks = anim_ticks,
      .mapMutationEpoch = session_ ? session_->getMapMutationEpoch() : 0u,
      .activeHouseId = active_house_id,
      .activeZoneId = live_zone_id,
      .isZoneBrushActive = is_zone_brush_active,
  });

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

  const bool teleport_picking =
      input_controller_ && input_controller_->isTeleportPicking();
  const bool brush_stroke_active =
      input_.isDragSelecting() && input_.dragStartedWithBrush() &&
      !frame.any_popup_open;
  const bool show_preview =
      !teleport_picking && session_ &&
      session_->getPreviewService().hasPreview() && !frame.any_popup_open &&
      (is_hovered_ || drag_preview_active_ || brush_stroke_active) &&
      !tab_preview_active;
  if (show_preview) {
    renderPreviewOverlay(draw_list, map, renderer, anim_ticks, frame.mouse_pos);
  }

  if (teleport_picking) {
    const bool hovering_canvas = is_hovered_ && !frame.any_popup_open;
    wants_crosshair_cursor_ = hovering_canvas && !input_.isPanning();
    if (input_.isPanning()) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (hovering_canvas && overlay_host_) {
      overlay_host_->renderTeleportPickOverlay(TeleportPickOverlayRequest{
          .drawList = draw_list,
          .camera = &camera_,
          .map = map,
          .mousePos = frame.mouse_pos,
      });
    }
    return;
  }
  wants_crosshair_cursor_ = false;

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
      draw_list, frame.mouse_pos, camera_, overlay_host_.get(), cursor_spec,
      show_cursor_chip, renderer ? renderer->getClientData() : nullptr,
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
  wants_crosshair_cursor_ = false;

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
  if (!overlay_host_) {
    return;
  }

  size_t selection_count = 0;
  size_t unique_tile_count = 0;
  if (session_) {
    const auto &sel = session_->getSelectionService();
    selection_count = sel.size();
    unique_tile_count = sel.getUniqueTileCount();
  }
  overlay_host_->renderStatusOverlay(StatusOverlayRequest{
      .drawList = ImGui::GetWindowDrawList(),
      .camera = &camera_,
      .selectionCount = selection_count,
      .showCursorInStatus = show_cursor_in_status,
      .framerate = ImGui::GetIO().Framerate,
      .uniqueTileCount = unique_tile_count,
  });
}

void MapPanel::renderPreviewOverlay(ImDrawList *draw_list,
                                    const Domain::ChunkedMap *map,
                                    Rendering::MapRenderer *renderer,
                                    const Rendering::AnimationTicks *anim_ticks,
                                    const glm::vec2 &mouse_pos) {
  if (!session_ || !overlay_host_ || !view_settings_) {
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

  overlay_host_->renderPreviewOverlay(PreviewOverlayRequest{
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
      .showSpecialTiles = view_settings_->show_special_tiles,
      .showAllFloors = view_settings_->show_all_floors,
      .floorVisibilityMode = view_settings_->floor_visibility_mode,
      .currentFloor = camera_.getCurrentFloor(),
      .previewRevision = preview_rev,
      .providerId = preview_service.getProviderGeneration(),
  });
}

} // namespace MapEditor::UI
