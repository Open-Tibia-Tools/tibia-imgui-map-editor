#include "MapPanel.h"
#include "Application/EditorSession.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Brushes/BrushController.h"
#include "Controllers/MapInputController.h"
#include "Core/Config.h"
#include "Presentation/NotificationHelper.h"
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
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>
#include <type_traits>

namespace MapEditor {
namespace UI {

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

void MapPanel::setEditorSession(AppLogic::EditorSession *session) {
  if (session_ != session) {
    resetInputState();
    if (overlay_manager_) overlay_manager_->getDoorIndicatorOverlay().clearCache();
  }
  session_ = session;
  if (!session_ && overlay_manager_) overlay_manager_->getStatusOverlay().clearBounds();
  // Register SelectionOverlay as observer of SelectionService
  if (overlay_manager_) {
    overlay_manager_->bindSelectionService(
        session ? &session->getSelectionService() : nullptr);
    overlay_manager_->setSelectionProvider(
        session ? session->getSelectionProvider() : nullptr);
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

template <typename MapType>
void MapPanel::renderInternal(MapType *map, Rendering::RenderState &state,
                              Rendering::MapRenderer *renderer,
                              const Rendering::AnimationTicks *anim_ticks) {
  // Calculate viewport
  const ImVec2 cursor_pos = ImGui::GetCursorScreenPos();
  const ImVec2 avail_size = ImGui::GetContentRegionAvail();

  const float x = std::floor(cursor_pos.x);
  const float y = std::floor(cursor_pos.y);
  const float w = std::max(1.0f, std::floor(avail_size.x));
  const float h = std::max(1.0f, std::floor(avail_size.y));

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
  const glm::vec2 mouse_pos(io.MousePos.x, io.MousePos.y);
  const bool any_popup_open = ImGui::IsPopupOpen(
      "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
  const bool window_hovered_for_overlay =
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
  const bool over_status_overlay =
      !any_popup_open && window_hovered_for_overlay && overlay_manager_ &&
      overlay_manager_->getStatusOverlay().isPointOverOverlay(mouse_pos);
  const bool canvas_hovered_raw = ImGui::IsItemHovered() && !any_popup_open;
  const bool canvas_active = ImGui::IsItemActive();

  is_hovered_ = canvas_hovered_raw && !over_status_overlay;
  is_focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

  // Prevent Dear ImGui from hijacking Tab / Alt for UI navigation while using map
  if (!any_popup_open && !io.WantTextInput &&
      (is_focused_ || input_.hasActiveInteraction()) &&
      ImGui::TestKeyOwner(ImGuiKey_Tab, canvas_id)) {
    ImGui::SetKeyOwner(ImGuiKey_Tab, canvas_id);
  }
  const bool alt_claimed =
      !any_popup_open && !io.WantTextInput &&
      (input_.isLassoActive() ||
       ((brush_controller_ && brush_controller_->hasBrush()) &&
        (is_hovered_ || input_.isDragSelecting())));
  if (alt_claimed) {
    ImGui::SetKeyOwner(ImGuiKey_LeftAlt, canvas_id);
    ImGui::SetKeyOwner(ImGuiKey_RightAlt, canvas_id);
  }

  const int64_t anim_item_ms = anim_ticks ? anim_ticks->global_ms : 0;
  const int64_t anim_creature_ms = anim_ticks ? anim_ticks->creature_ms : 0;
  if (input_controller_ && anim_ticks) {
    input_controller_->setAnimationTime(anim_item_ms, anim_creature_ms);
  }

  // Always dispatch input while hovered, focused, captured, pasting, or swapping walls.
  if (is_hovered_ || canvas_active || is_focused_ || input_.hasActiveInteraction() ||
      (session_ && session_->isPasting()) ||
      (brush_controller_ && brush_controller_->isWallSwapPreviewActive())) {
    input_.handleInput(camera_, session_, input_controller_,
                       selection_settings_, is_hovered_, is_focused_,
                       anim_item_ms);
  }

  // Magic Wand live preview (Tab held) or optional 0-I/O hover target preview
  const bool tab_preview_active =
      input_controller_ && session_ && is_hovered_ && !io.WantTextInput &&
      !io.AppFocusLost && ImGui::IsKeyDown(ImGuiKey_Tab) &&
      !input_.hasActiveInteraction() && !session_->isPasting() && !(brush_controller_ && brush_controller_->isWallSwapPreviewActive());
  if (input_controller_) {
    const bool has_brush =
        (brush_controller_ && brush_controller_->hasBrush()) ||
        input_controller_->hasBrush();
    if (tab_preview_active) {
      const Domain::Position tile_pos = camera_.screenToTile(mouse_pos);
      const glm::vec2 tile_screen = camera_.tileToScreen(tile_pos);
      const glm::vec2 pixel_offset =
          (mouse_pos - tile_screen) / camera_.getZoom();
      input_controller_->updateMagicWandPreview(
          camera_, tile_pos, pixel_offset, io.KeyCtrl, session_, anim_item_ms);
      input_controller_->clearHoverTarget();
    } else {
      input_controller_->clearMagicWandPreview();
      const bool can_hover_pick =
          session_ && selection_settings_ &&
          selection_settings_->hover_highlight && is_hovered_ && !has_brush &&
          !input_.hasActiveInteraction() && !session_->isPasting();
      if (can_hover_pick) {
        const Domain::Position tile_pos = camera_.screenToTile(mouse_pos);
        const glm::vec2 tile_screen = camera_.tileToScreen(tile_pos);
        const glm::vec2 pixel_offset =
            (mouse_pos - tile_screen) / camera_.getZoom();
        input_controller_->updateHoverTarget(tile_pos, pixel_offset, session_,
                                             camera_.getZoom(), anim_item_ms);
      } else {
        input_controller_->clearHoverTarget();
      }
    }
  }

  // Keep ViewSettings and session ViewState synchronized with live camera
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

  const Rendering::ISelectionDataProvider *selection_provider =
      session_ ? session_->getSelectionProvider() : nullptr;

  uint32_t active_house_id = 0;
  if (brush_controller_) {
    if (const auto *brush = brush_controller_->getCurrentBrush()) {
      if (brush->getType() == Brushes::BrushType::House &&
          brush_controller_->getHouseBrush()) {
        active_house_id = brush_controller_->getHouseBrush()->getHouseId();
      } else if (brush->getType() == Brushes::BrushType::HouseExit &&
                 brush_controller_->getHouseExitBrush()) {
        active_house_id = brush_controller_->getHouseExitBrush()->getHouseId();
      }
    }
  }

  if (map && renderer) {
    // Update renderer camera
    renderer->setCameraPosition(camera_.getCameraPosition().x,
                                camera_.getCameraPosition().y);
    renderer->setSelectionProvider(selection_provider);
    renderer->setCurrentHouseId(active_house_id);

    // Push LOD state to renderer and overlays
    const bool is_lod_active =
        Rendering::LODPolicy::isLodActive(camera_.getZoom());
    renderer->setLODMode(is_lod_active);
    if (overlay_manager_) {
      overlay_manager_->setLODMode(is_lod_active);
    }

    // Render map to framebuffer
    if constexpr (std::is_same_v<MapType, Domain::ChunkedMap>) {
      renderer->render(*map, state,
                       static_cast<int>(camera_.getViewportSize().x),
                       static_cast<int>(camera_.getViewportSize().y),
                       anim_ticks ? *anim_ticks : Rendering::AnimationTicks{});
    }

    // Display rendered texture
    uint32_t tex_id = renderer->getTextureId();
    if (tex_id != 0) {
      ImGui::SetCursorScreenPos(
          ImVec2(camera_.getViewportPos().x, camera_.getViewportPos().y));
      ImGui::Image(
          (void *)(intptr_t)tex_id,
          ImVec2(camera_.getViewportSize().x, camera_.getViewportSize().y),
          ImVec2(0, 1), ImVec2(1, 0));
    }
  } else {
    renderBackground();
  }

  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  draw_list->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);

  // Grid
  const bool grid_visible =
      view_settings_ ? view_settings_->show_grid : show_grid_;
  if (grid_visible && overlay_manager_) {
    overlay_manager_->getGridOverlay().render(
        draw_list, camera_.getCameraPosition(), camera_.getViewportPos(),
        camera_.getViewportSize(), camera_.getZoom());
  }

  // Selection overlay (multi-floor spawn highlights, dashed marquee box, hover)
  if (overlay_manager_) {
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
      hatch_col = ImGui::ColorConvertFloat4ToU32(
          ImVec4(hc[0], hc[1], hc[2], hatch_a));
    }

    if (input_controller_) {
      if (const auto *wand_preview = input_controller_->getMagicWandPreview();
          wand_preview && wand_preview->valid) {
        selection_overlay.renderMagicWandPreview(
            draw_list, camera_, *wand_preview, mouse_pos, hover_col, hatch_col);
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

  // Overlay rendering (spawns, waypoints, tooltips, drag/paste/brush previews)
  if (map && overlay_manager_ && view_settings_) {
    if constexpr (std::is_same_v<MapType, Domain::ChunkedMap>) {
      const Rendering::OverlayCollector *overlay_collector =
          &state.overlay_collector;

      overlay_manager_->setSelectionProvider(selection_provider);
      overlay_manager_->getOverlayRenderer().render(
          map, renderer ? renderer->getClientData() : nullptr,
          renderer ? renderer->getSpriteManager() : nullptr,
          renderer ? renderer->getOverlaySpriteCache() : nullptr,
          *view_settings_, camera_.getViewportPos(), camera_.getViewportSize(),
          camera_.getCameraPosition(), camera_.getZoom(),
          camera_.getCurrentFloor(), overlay_collector);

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
          is_zone_brush_active, view_settings_->show_as_minimap,
          camera_.getZoom());
      zone_overlay.render(draw_list, camera_, map, camera_.getCurrentFloor(),
                          draw_zones, view_settings_->show_zone_borders);

      // Drag preview via unified PreviewService
      if (input_.shouldShowDragPreview() && session_ &&
          !input_.dragStartedWithBrush()) {
        auto &previewService = session_->getPreviewService();

        if (!drag_preview_active_) {
          auto provider =
              std::make_unique<Services::Preview::DragPreviewProvider>(
                  session_->getSelectionService(), map,
                  input_.getDragStartTile());
          previewService.setProvider(std::move(provider));
          drag_preview_active_ = true;
        }

        const Domain::Position mouse_tile = camera_.screenToTile(mouse_pos);
        previewService.updateCursor(mouse_tile);
      } else if (drag_preview_active_) {
        if (session_) {
          session_->getPreviewService().clearPreview();
        }
        drag_preview_active_ = false;
      }

      // Unified brush / drag / paste preview (via PreviewService)
      const bool brush_stroke_active =
          input_.isDragSelecting() && input_.dragStartedWithBrush() &&
          !any_popup_open;
      const bool show_preview =
          session_ && session_->getPreviewService().hasPreview() &&
          (is_hovered_ || drag_preview_active_ || brush_stroke_active) &&
          !tab_preview_active;
      if (show_preview) {
        const Domain::Position mouse_tile = camera_.screenToTile(mouse_pos);

        // Compute fractional position within tile (0..1) for sub-tile precision
        const float floor_offset = Rendering::FloorIterator::getFloorOffset(
            camera_.getCurrentFloor(), camera_.getCurrentFloor());
        const float offset_tiles = floor_offset / Config::Rendering::TILE_SIZE;
        glm::vec2 local = mouse_pos - camera_.getViewportPos() -
                          camera_.getViewportSize() * 0.5f;
        local /= (Config::Rendering::TILE_SIZE * camera_.getZoom());
        const float world_x =
            camera_.getCameraPosition().x + local.x + offset_tiles;
        const float world_y =
            camera_.getCameraPosition().y + local.y + offset_tiles;
        const float fracX = world_x - std::floor(world_x);
        const float fracY = world_y - std::floor(world_y);

        auto &previewService = session_->getPreviewService();
        const ImGuiIO &io = ImGui::GetIO();
        uint32_t previewModifiers = 0;
        if (io.KeyAlt) {
          previewModifiers |= Brushes::Modifiers::Alt;
        }
        if (io.KeyShift) {
          previewModifiers |= Brushes::Modifiers::Shift;
        }
        if (io.KeyCtrl) {
          previewModifiers |= Brushes::Modifiers::Ctrl;
        }
        previewService.updateModifiers(previewModifiers);
        previewService.updateCursor(mouse_tile);
        previewService.updateFractional(fracX, fracY);

        const auto &previewTiles = previewService.getPreviewTiles();
        const uint64_t previewRev = previewService.getContentRevision();
        auto &previewOverlay = overlay_manager_->getPreviewOverlay();
        previewOverlay.setShowSpecialTiles(view_settings_->show_special_tiles);
        previewOverlay.render(
            draw_list, renderer ? renderer->getClientData() : nullptr,
            renderer ? renderer->getSpriteManager() : nullptr,
            renderer ? renderer->getOverlaySpriteCache() : nullptr,
            previewTiles, previewService.getAnchorPosition(), camera_.getCameraPosition(),
            camera_.getViewportPos(), camera_.getViewportSize(), camera_.getZoom(),
            previewService.getStyle(), map, anim_ticks, view_settings_->animate_items,
            view_settings_->animate_creatures, camera_.getCurrentFloor(), previewRev);
      }
      if (brush_controller_ && !tab_preview_active && (is_hovered_ || brush_stroke_active || brush_controller_->isWallSwapPreviewActive())) {
        if (const auto badge = brush_controller_->getActiveCursorBadge()) {
          overlay_manager_->getSelectionOverlay().renderCursorBadge(draw_list, mouse_pos, camera_, badge->text, badge->accentColorArgb);
        }
      }
    }
  }

  draw_list->PopClipRect();
  renderOverlay(is_hovered_ || (over_status_overlay && !any_popup_open));
}

template void MapPanel::renderInternal<Domain::ChunkedMap>(
    Domain::ChunkedMap *, Rendering::RenderState &, Rendering::MapRenderer *,
    const Rendering::AnimationTicks *);

void MapPanel::renderBackground() {
  ImDrawList *draw_list = ImGui::GetWindowDrawList();
  glm::vec2 pos = camera_.getViewportPos();
  glm::vec2 size = camera_.getViewportSize();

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
    if (const auto *provider = session_->getSelectionProvider()) {
      selection_count = provider->getSelectionCount();
      unique_tile_count = provider->getUniqueTileCount();
    }
  }
  overlay_manager_->getStatusOverlay().render(
      draw_list, camera_, selection_count, show_cursor_in_status,
      ImGui::GetIO().Framerate, unique_tile_count);
}

} // namespace UI
} // namespace MapEditor
