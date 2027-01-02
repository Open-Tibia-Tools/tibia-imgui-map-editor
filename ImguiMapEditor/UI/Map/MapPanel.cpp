#include "MapPanel.h"

#include "Brushes/BrushController.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Core/IMapInputHandler.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Map/MapRenderer.h"
#include "Core/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Preview/DragPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/MapPanelOverlayBuilder.h"
#include "UI/Utils/ImGuiTexture.h"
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

void MapPanel::setGpuContext(Rendering::GpuDevice *device,
                             Rendering::GpuPipelineCache *pipelines,
                             Rendering::GpuStagingRing *staging,
                             Rendering::GpuFrameContext *frame_ctx) {
  gpu_device_ = device;
  pipeline_cache_ = pipelines;
  staging_ring_ = staging;
  frame_ctx_ = frame_ctx;
  if (overlay_host_) {
    overlay_host_->setGpuContext(device, pipelines, staging, frame_ctx);
  }
}

void MapPanel::releaseGpuResources() {
  gpu_device_ = nullptr;
  pipeline_cache_ = nullptr;
  staging_ring_ = nullptr;
  frame_ctx_ = nullptr;
  if (overlay_host_) {
    overlay_host_->releaseGpuResources();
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

void MapPanel::clearCardInteractionState() noexcept {
  hovered_card_.reset();
  hovered_card_blocks_lmb_ = false;
  pending_card_action_ = std::monostate{};
  card_context_menu_.close();
  if (overlay_host_) {
    overlay_host_->setPinnedMapCard(std::nullopt);
  }
}

MapContextAction MapPanel::renderCardContextMenu(
    const MapCardContextMenu::RenderContext &ctx) {
  MapContextAction action = card_context_menu_.render(ctx);
  if (overlay_host_) {
    overlay_host_->setPinnedMapCard(card_context_menu_.getPinnedCardToken());
  }
  return action;
}

std::span<const Core::Tooltips::MapCardSlotDescriptor>
MapPanel::getRegisteredMapCardSlots() const noexcept {
  return overlay_host_
             ? overlay_host_->getRegisteredMapCardSlots()
             : std::span<const Core::Tooltips::MapCardSlotDescriptor>(
                   Core::Tooltips::BuiltinMapCardSlots::kBuiltinMapCardSlots);
}

void MapPanel::setMapCardChordHudState(
    const Core::Tooltips::MapCardChordHudState &state) noexcept {
  if (overlay_host_) {
    overlay_host_->setMapCardChordHudState(state);
  }
}

void MapPanel::resetInputState() {
  if (drag_preview_active_ && session_) {
    session_->getPreviewService().clearPreview();
  }
  drag_preview_active_ = false;
  preview_tile_overrides_.clear();
  composite_tile_overrides_.setProviders(nullptr, nullptr);
  last_hud_clicked_slot_.reset();
  clearCardInteractionState();
  input_.reset(input_controller_, session_);
}

void MapPanel::syncToolShortcuts(const ToolShortcutFrameState &frame_state) {
  input_.syncToolShortcuts(session_, selection_settings_, frame_state);
}

void MapPanel::setEditorSession(Core::IEditorSessionView *session) {
  const bool session_changed = (session_ != session);
  if (session_changed) {
    resetInputState();
    retained_tile_overrides_.reset();
    has_last_cam_state_ = false;
    camera_settle_frames_ = 0;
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

  input_.syncToolShortcuts(session_, selection_settings_,
                           {.is_hovered = is_hovered_,
                            .is_focused = is_focused_,
                            .any_popup_open = frame.any_popup_open});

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

  hovered_card_.reset();
  hovered_card_blocks_lmb_ = false;
  const bool over_card_hud =
      overlay_host_ && is_hovered_ && !frame.any_popup_open &&
      !frame.over_status_overlay &&
      overlay_host_->isPointOverMapCardHud(frame.mouse_pos);
  const bool modal_tool_active =
      (input_controller_ && input_controller_->isTeleportPicking()) ||
      (session_ && session_->isPasting()) ||
      (brush_controller_ && brush_controller_->isBucketMode()) ||
      input_.hasActiveInteraction();
  if (!over_card_hud && overlay_host_ && is_hovered_ && !frame.any_popup_open &&
      !frame.over_status_overlay && !modal_tool_active) {
    hovered_card_ = overlay_host_->hitTestMapCard(frame.mouse_pos);
  }
  hovered_card_blocks_lmb_ =
      hovered_card_.has_value() &&
      hovered_card_->interaction.hasPrimaryProperties();
  const MapPanelPointerBlock pointer_block{
      .left_click = over_card_hud || hovered_card_blocks_lmb_,
      .right_click = over_card_hud || hovered_card_.has_value(),
  };

  if (is_hovered_ || frame.canvas_active || is_focused_ ||
      input_.hasActiveInteraction() ||
      (!frame.any_popup_open && out_tool_state.isPasteActive())) {
    input_.handleInput(camera_, session_, input_controller_, selection_settings_,
                       is_hovered_, is_focused_, anim_item_ms, pointer_block);
  }

  if (over_card_hud && view_settings_ &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    uint8_t clicked_slot = 0u;
    if (overlay_host_->handleMapCardHudClick(frame.mouse_pos, *view_settings_,
                                             clicked_slot)) {
      last_hud_clicked_slot_ = clicked_slot;
      input_.swallowNextLeftRelease();
    }
  } else if (hovered_card_.has_value() &&
             ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    card_context_menu_.show(*hovered_card_);
    if (overlay_host_) {
      overlay_host_->setPinnedMapCard(hovered_card_->card_token);
    }
  }
  if (!over_card_hud && hovered_card_blocks_lmb_ &&
      !io.KeyCtrl && !io.KeyShift && !io.KeyAlt &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    pending_card_action_ = ContextActions::OpenPropertiesAction{
        .target = hovered_card_->interaction.properties_target};
    input_.swallowNextLeftRelease();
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

  if (over_card_hud || hovered_card_blocks_lmb_) {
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
    input_controller_->updateMagicWandPreview(
        camera_, tile_pos, pixel_offset, io.KeyCtrl, session_, anim_item_ms);
    input_controller_->clearHoverTarget();
  } else if (bucket_preview_active) {
    input_controller_->clearMagicWandPreview();
    input_controller_->clearHoverTarget();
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

void MapPanel::setCameraPosition(float x, float y) {
  camera_.setCameraPosition(x, y);
  syncCameraSettings();
}

void MapPanel::setZoom(float zoom) {
  camera_.setZoom(zoom);
  syncCameraSettings();
}

void MapPanel::zoomIn() {
  setZoom(camera_.getZoom() + Config::Camera::ZOOM_STEP);
}

void MapPanel::zoomOut() {
  setZoom(camera_.getZoom() - Config::Camera::ZOOM_STEP);
}

void MapPanel::zoomReset() {
  setZoom(1.0f);
}

void MapPanel::setCurrentFloor(int16_t floor) {
  camera_.setCurrentFloor(floor);
  syncCameraSettings();
}

void MapPanel::floorUp() {
  camera_.floorUp();
  syncCameraSettings();
}

void MapPanel::floorDown() {
  camera_.floorDown();
  syncCameraSettings();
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

MapPanel::PreviewSyncResult MapPanel::syncActivePreviewProvider(
    Domain::ChunkedMap *map, Rendering::MapRenderer *renderer,
    const FrameCapture &frame, bool tab_preview_active) {
  PreviewSyncResult result;
  result.teleport_picking =
      input_controller_ && input_controller_->isTeleportPicking();
  result.brush_stroke_active =
      input_.isDragSelecting() && input_.dragStartedWithBrush() &&
      !frame.any_popup_open;

  if (map && input_.shouldShowDragPreview() && session_ &&
      !input_.dragStartedWithBrush()) {
    auto &preview_service = session_->getPreviewService();
    if (!drag_preview_active_) {
      preview_service.setProvider(
          std::make_unique<Services::Preview::DragPreviewProvider>(
              session_->getSelectionService(), map, input_.getDragStartTile()));
      drag_preview_active_ = true;
    }
  } else if (drag_preview_active_) {
    if (session_) {
      session_->getPreviewService().clearPreview();
    }
    drag_preview_active_ = false;
  }

  const bool has_active_stroke_changes =
      session_ != nullptr &&
      session_->getPreviewService().getActiveStrokeTracker().isActive() &&
      session_->getPreviewService().getActiveStrokeTracker().hasChanges();
  result.show_preview =
      map != nullptr && !result.teleport_picking && session_ != nullptr &&
      (session_->getPreviewService().hasPreview() ||
       has_active_stroke_changes) &&
      !frame.any_popup_open &&
      (is_hovered_ || drag_preview_active_ || result.brush_stroke_active) &&
      !tab_preview_active &&
      (!hovered_card_blocks_lmb_ || result.brush_stroke_active ||
       drag_preview_active_);

  if (result.show_preview) {
    auto &preview_service = session_->getPreviewService();
    const auto &stroke_tracker = preview_service.getActiveStrokeTracker();
    const bool modern_active_stroke =
        highlight_settings_ &&
        highlight_settings_->mode == Core::HighlightMode::Modern &&
        stroke_tracker.isActive() && stroke_tracker.hasChanges();

    if (!modern_active_stroke || stroke_tracker.isEraseStroke()) {
      const float offset_tiles =
          Core::FloorIterator::getFloorOffset(camera_.getCurrentFloor(),
                                                   camera_.getCurrentFloor()) /
          Config::Rendering::TILE_SIZE;
      const glm::vec2 local =
          (frame.mouse_pos - camera_.getViewportPos() -
           camera_.getViewportSize() * 0.5f) /
          (Config::Rendering::TILE_SIZE * camera_.getZoom());
      const glm::vec2 world_pos =
          camera_.getCameraPosition() + local + glm::vec2(offset_tiles);

      const uint32_t preview_modifiers =
          (brush_controller_ && brush_controller_->isInStroke())
              ? brush_controller_->getLatchedStrokeModifiers()
              : MapPanelInput::readBrushModifiers(ImGui::GetIO());
      preview_service.updateModifiers(preview_modifiers);
      preview_service.updateCursor(camera_.screenToTile(frame.mouse_pos));
      preview_service.updateFractional(world_pos.x - std::floor(world_pos.x),
                                       world_pos.y - std::floor(world_pos.y));
    }

    const glm::vec2 vp_pos = camera_.getViewportPos();
    const glm::vec2 vp_size = camera_.getViewportSize();
    const Domain::Position vp_tl = camera_.screenToTile(vp_pos);
    const Domain::Position vp_br = camera_.screenToTile(vp_pos + vp_size);
    const Domain::ViewportTileBounds vp_bounds{
        .min_x = std::min(vp_tl.x, vp_br.x),
        .min_y = std::min(vp_tl.y, vp_br.y),
        .max_x = std::max(vp_tl.x, vp_br.x),
        .max_y = std::max(vp_tl.y, vp_br.y),
    };
    const float zoom = camera_.getZoom();
    const Core::PreviewDetailTier detail_tier =
        Core::RenderLodPolicy::resolvePreviewTier(
            zoom, preview_service.getEstimatedTileCount(),
            preview_service.getEstimatedChunkCount());
    preview_service.updateFrameContext(Services::Preview::PreviewFrameContext{
        .viewport_bounds = vp_bounds,
        .detail_tier = detail_tier,
        .has_viewport = vp_size.x > 0.0f && vp_size.y > 0.0f,
    });

    if (modern_active_stroke) {
      // Live-mutating brush stroke: ChunkedMap already holds the live tiles,
      // so TerrainPass receives ZERO stroke overrides (cached GPU chunk VBOs,
      // 100% opaque, zero brightness snap on mouse-up). Skip getPreviewTiles()
      // completely on non-erase strokes to avoid triggering lazy hover plans.
      preview_tile_overrides_.clear();
    } else if (highlight_settings_ &&
               highlight_settings_->mode == Core::HighlightMode::Modern) {
      if (!Core::RenderLodPolicy::isSpriteSilhouetteAllowed(zoom)) {
        preview_tile_overrides_.clear();
      } else {
        preview_service.prepare();
        const auto &preview_tiles = preview_service.getPreviewTiles();
        if (!preview_tiles.empty()) {
          const uint64_t combined_map_rev =
              (static_cast<uint64_t>(map->getRevision()) << 32) |
              static_cast<uint32_t>(session_->getMapMutationEpoch());
          preview_tile_overrides_.rebuild(
              *map, renderer ? renderer->getClientData() : nullptr,
              preview_tiles, preview_service.getAnchorPosition(),
              highlight_settings_->modern_preview_translucent,
              preview_service.getContentRevision(),
              preview_service.getProviderGeneration(), combined_map_rev, zoom);
        } else {
          preview_tile_overrides_.clear();
        }
      }
    } else {
      preview_tile_overrides_.clear();
    }
  } else {
    preview_tile_overrides_.clear();
  }

  const std::shared_ptr<const Domain::ITileOverrideProvider> replace_overrides =
      (map && renderer && replace_preview_ && replace_preview_->enabled &&
       !replace_preview_hold_before_)
          ? replace_preview_->tile_overrides
          : nullptr;
  retained_tile_overrides_ = replace_overrides;

  result.preview_overrides =
      (map && renderer && preview_tile_overrides_.isActive())
          ? &preview_tile_overrides_
          : nullptr;
  const Domain::ITileOverrideProvider *replace_ptr = replace_overrides.get();
  if (result.preview_overrides && replace_ptr) {
    composite_tile_overrides_.setProviders(result.preview_overrides,
                                           replace_ptr);
    result.effective_overrides = &composite_tile_overrides_;
  } else {
    composite_tile_overrides_.setProviders(nullptr, nullptr);
    result.effective_overrides =
        result.preview_overrides ? result.preview_overrides : replace_ptr;
  }
  return result;
}

void MapPanel::renderCanvas(
    Domain::ChunkedMap *map, Rendering::RenderState &state,
    Rendering::MapRenderer *renderer,
    const Rendering::AnimationTicks *anim_ticks,
    const Rendering::ISelectionDataProvider *selection_provider,
    uint32_t active_house_id,
    const Domain::ITileOverrideProvider *tile_overrides) {
  if (!map || !renderer) {
    state.overlay_collector.clear();
    renderBackground();
    return;
  }

  renderer->setCameraPosition(camera_.getCameraPosition().x,
                              camera_.getCameraPosition().y);
  renderer->setSelectionProvider(selection_provider);
  renderer->setClassicSelectionShade(
      !highlight_settings_ ||
      highlight_settings_->mode == Core::HighlightMode::Classic);
  renderer->setCurrentHouseId(active_house_id);
  const bool is_lod_active = Rendering::LODPolicy::isLodActive(camera_.getZoom());
  renderer->setLODMode(is_lod_active);
  if (overlay_host_) {
    overlay_host_->setLODMode(is_lod_active);
  }
  {
    const ImVec2 fb_scale = ImGui::GetIO().DisplayFramebufferScale;
    renderer->setFramebufferScale(fb_scale.x, fb_scale.y);
    ScopedRendererTileOverrides override_guard(renderer, tile_overrides);
    if (frame_ctx_ != nullptr && frame_ctx_->commandBuffer() != nullptr) {
      renderer->render(*frame_ctx_, *map, state,
                       static_cast<int>(camera_.getViewportSize().x),
                       static_cast<int>(camera_.getViewportSize().y),
                       anim_ticks ? *anim_ticks : Rendering::AnimationTicks{});
    }
  }
  if (const Core::TextureHandle tex_handle = renderer->getTextureHandle();
      tex_handle.isValid()) {
    ImGui::SetCursorScreenPos(
        ImVec2(camera_.getViewportPos().x, camera_.getViewportPos().y));
    UI::imageNearest(
        tex_handle,
        ImVec2(camera_.getViewportSize().x, camera_.getViewportSize().y),
        ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
  }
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
  const uint32_t active_house_id =
      MapPanelOverlayBuilder::resolveActiveHouseId(brush_controller_);

  const glm::vec2 cam_pos = camera_.getCameraPosition();
  const float cam_zoom = camera_.getZoom();
  const bool moved_this_frame =
      has_last_cam_state_ &&
      (std::abs(cam_pos.x - last_cam_pos_.x) > 1e-4f ||
       std::abs(cam_pos.y - last_cam_pos_.y) > 1e-4f ||
       std::abs(cam_zoom - last_cam_zoom_) > 1e-4f);
  if (moved_this_frame) {
    camera_settle_frames_ = 3;
  } else if (camera_settle_frames_ > 0) {
    --camera_settle_frames_;
  }
  const bool is_camera_moving = (camera_settle_frames_ > 0);
  last_cam_pos_ = cam_pos;
  last_cam_zoom_ = cam_zoom;
  has_last_cam_state_ = true;

  const PreviewSyncResult preview_sync =
      syncActivePreviewProvider(map, renderer, frame, tab_preview_active);

  renderCanvas(map, state, renderer, anim_ticks, selection_provider,
               active_house_id, preview_sync.effective_overrides);

  const MapPanelOverlayBuildContext overlay_ctx{
      .camera = &camera_,
      .input = &input_,
      .session = session_,
      .renderer = renderer,
      .view_settings = view_settings_,
      .selection_settings = selection_settings_,
      .highlight_settings = highlight_settings_,
      .brush_controller = brush_controller_,
      .input_controller = input_controller_,
      .selection_provider = selection_provider,
      .active_house_id = active_house_id,
  };

  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  draw_list->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
  if (overlay_host_) {
    overlay_host_->setGpuContext(gpu_device_, pipeline_cache_, staging_ring_,
                                 frame_ctx_);
    overlay_host_->renderSelectionOverlays(
        MapPanelOverlayBuilder::buildSelectionOverlayRequest(
            overlay_ctx, draw_list, map, anim_ticks, frame.mouse_pos,
            is_camera_moving));
    if (map && view_settings_) {
      overlay_host_->renderWorldOverlays(
          MapPanelOverlayBuilder::buildWorldOverlayRequest(
              overlay_ctx, draw_list, map, state, anim_ticks,
              preview_sync.effective_overrides, frame.mouse_pos,
              is_hovered_ && !frame.any_popup_open));
      if (preview_sync.show_preview && session_) {
        overlay_host_->renderPreviewOverlay(
            MapPanelOverlayBuilder::buildPreviewOverlayRequest(
                overlay_ctx, draw_list, map, anim_ticks,
                preview_sync.preview_overrides,
                preview_sync.effective_overrides));
      }
      if (hovered_card_blocks_lmb_ && !input_.isPanning()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        wants_crosshair_cursor_ = false;
      } else {
        wants_crosshair_cursor_ = MapPanelOverlayBuilder::presentCanvasCursor(
            overlay_ctx, draw_list, map, overlay_host_.get(), tool_state,
            frame.mouse_pos,
            {.is_hovered = is_hovered_,
             .any_popup_open = frame.any_popup_open,
             .teleport_picking = preview_sync.teleport_picking,
             .brush_stroke_active = preview_sync.brush_stroke_active});
      }
    }
  }
  draw_list->PopClipRect();

  if (overlay_host_) {
    const bool show_cursor_in_status =
        is_hovered_ || (frame.over_status_overlay && !frame.any_popup_open);
    overlay_host_->renderStatusOverlay(
        MapPanelOverlayBuilder::buildStatusOverlayRequest(
            overlay_ctx, draw_list, show_cursor_in_status));
  }
}

void MapPanel::renderBackground() {
  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  const glm::vec2 pos = camera_.getViewportPos();
  const glm::vec2 size = camera_.getViewportSize();

  draw_list->AddRectFilled(ImVec2(pos.x, pos.y),
                           ImVec2(pos.x + size.x, pos.y + size.y),
                           Config::Colors::MAP_BACKGROUND);
}

void MapPanel::renderFrozenViewport(Rendering::MapRenderer *renderer) {
  const ImVec2 cursor_pos = ImGui::GetCursorScreenPos();
  const ImVec2 avail_size = ImGui::GetContentRegionAvail();

  const float x = std::floor(cursor_pos.x);
  const float y = std::floor(cursor_pos.y);
  const float w = std::max(1.0f, std::floor(avail_size.x));
  const float h = std::max(1.0f, std::floor(avail_size.y));

  camera_.setViewport(glm::vec2(x, y), glm::vec2(w, h));
  is_hovered_ = false;
  is_focused_ = false;
  wants_crosshair_cursor_ = false;
  clearCardInteractionState();

  if (renderer) {
    if (const Core::TextureHandle tex_handle = renderer->getTextureHandle();
        tex_handle.isValid()) {
      ImGui::SetCursorScreenPos(ImVec2(x, y));
      UI::imageNearest(tex_handle, ImVec2(w, h), ImVec2(0.0f, 0.0f),
                       ImVec2(1.0f, 1.0f));
    } else {
      renderBackground();
    }
  } else {
    renderBackground();
  }

  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h),
                           IM_COL32(0, 0, 0, 72));
}

} // namespace MapEditor::UI
