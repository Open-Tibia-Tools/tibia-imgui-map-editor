#include "MainWindow.h"

#include "Core/IEditorSessionView.h"
#include "Core/ISessionTabProvider.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/Theme.h"
#include "UI/Map/MapCardContextMenu.h"
#include "UI/Utils/UIUtils.h"
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

namespace SC = SemanticColors;

namespace {

ImVec4 computeTabColor(bool is_modified, bool is_active) {
  if (is_modified) {
    if (is_active) {
      const float t = (std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f) *
                       0.5f) +
                      0.5f;
      const ImVec4 color_green(SC::SAVED.x, SC::SAVED.y, SC::SAVED.z, 0.7f);
      const ImVec4 color_yellow(SC::MODIFIED.x, SC::MODIFIED.y, SC::MODIFIED.z,
                                0.7f);
      return ImVec4(color_green.x + (color_yellow.x - color_green.x) * t,
                    color_green.y + (color_yellow.y - color_green.y) * t,
                    color_green.z + (color_yellow.z - color_green.z) * t, 0.7f);
    }
    return ImVec4(SC::GOLD.x, SC::GOLD.y, SC::GOLD.z, 0.7f);
  }
  return ImVec4(SC::SAVED.x, SC::SAVED.y, SC::SAVED.z, 0.7f);
}

[[nodiscard]] float effectiveNodeArea(const ImGuiDockNode *node) noexcept {
  if (!node) {
    return -1.0f;
  }
  const float w = (node->Size.x > 0.0f) ? node->Size.x : node->SizeRef.x;
  const float h = (node->Size.y > 0.0f) ? node->Size.y : node->SizeRef.y;
  return w * h;
}

[[nodiscard]] ImGuiDockNode *findLargestLeafNode(ImGuiDockNode *node) noexcept {
  if (!node) {
    return nullptr;
  }
  if (node->IsLeafNode()) {
    return node;
  }
  ImGuiDockNode *left = findLargestLeafNode(node->ChildNodes[0]);
  ImGuiDockNode *right = findLargestLeafNode(node->ChildNodes[1]);
  if (!left) {
    return right;
  }
  if (!right) {
    return left;
  }
  return (effectiveNodeArea(right) > effectiveNodeArea(left)) ? right : left;
}

[[nodiscard]] ImGuiID resolveMapTabDockNodeId(ImGuiID dockspace_id) {
  if (dockspace_id == 0) {
    return 0;
  }
  if (ImGuiDockNode *central = ImGui::DockBuilderGetCentralNode(dockspace_id);
      central != nullptr && central->ID != 0) {
    return central->ID;
  }
  if (ImGuiDockNode *root = ImGui::DockBuilderGetNode(dockspace_id);
      root != nullptr) {
    if (ImGuiDockNode *best_leaf = findLargestLeafNode(root);
        best_leaf != nullptr && best_leaf->ID != 0) {
      best_leaf->SetLocalFlags(best_leaf->LocalFlags |
                               ImGuiDockNodeFlags_CentralNode);
      root->CentralNode = best_leaf;
      return best_leaf->ID;
    }
  }
  return dockspace_id;
}

void prepareCentralMapWindow(ImGuiID map_dock_id) {
  ImGuiWindowClass map_window_class{};
  map_window_class.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoUndocking;
  ImGui::SetNextWindowClass(&map_window_class);
  if (map_dock_id != 0) {
    ImGui::SetNextWindowDockID(map_dock_id, ImGuiCond_Always);
  }
  ImGui::SetNextWindowCollapsed(false, ImGuiCond_Always);
}

} // namespace

MainWindow::MainWindow(Services::ViewSettings &view_settings,
                       UI::MapPanel &map_panel,
                       UI::IngameBoxWindow &ingame_box_window,
                       MenuBar &menu_bar,
                       Core::ISessionTabProvider *tab_manager)
    : view_settings_(view_settings), map_panel_(map_panel),
      ingame_box_window_(ingame_box_window), menu_bar_(menu_bar),
      tab_manager_(tab_manager) {}

void MainWindow::renderLightingToolbar() {
  ImGui::Checkbox("Enable Lighting", &view_settings_.map_lighting_enabled);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0f);
  ImGui::SliderInt("##srv_int", &view_settings_.map_server_light_intensity, 0,
                   255);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Server World Light Intensity (0-255)");
  }
  ImGui::SameLine();
  UI::renderLightColorSwatchButton(
      "##map_light_color", "##map_light_color_popup",
      view_settings_.map_server_light_color, ImGui::GetFrameHeight());
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0f);
  ImGui::SliderInt("##cli_amb", &view_settings_.map_client_ambient_percent, 0,
                   100, "%d%%");
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Client Ambient Floor (%%): underground ignores server "
                      "light; slider raises minimum ambient.");
  }
  ImGui::Separator();
}

bool MainWindow::renderMapTab(int tab_index, Core::IEditorSessionView &session,
                              Rendering::RenderingManager *rendering_manager,
                              Rendering::MapRenderer *map_renderer,
                              const Rendering::AnimationTicks *anim_ticks,
                              uint32_t map_dock_id,
                              bool select_active_this_frame,
                              UI::MapContextAction &out_context_action) {
  const std::string escaped_name =
      UI::Utils::escapeImGuiLabel(session.getDisplayName());
  const std::string window_name =
      std::format("{}###MapSession{}", escaped_name, session.getID());

  bool is_open = true;
  const ImGuiWindowFlags window_flags =
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs |
      ImGuiWindowFlags_NoSavedSettings;

  const bool is_modified = session.isModified();
  const bool is_active = (tab_manager_->getActiveTabIndex() == tab_index);
  int pushed_colors = 0;

  if (is_modified || is_active) {
    const ImVec4 tab_color = computeTabColor(is_modified, is_active);
    ImGui::PushStyleColor(ImGuiCol_Tab, tab_color);
    ImGui::PushStyleColor(ImGuiCol_TabSelected, tab_color);
    ImGui::PushStyleColor(ImGuiCol_TabHovered, tab_color);
    pushed_colors = 3;
  }

  const bool tabs_frozen = tab_mutations_frozen_ || input_blocked_;

  prepareCentralMapWindow(static_cast<ImGuiID>(map_dock_id));
  const bool can_focus_window =
      !tabs_frozen && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
  if (is_active && select_active_this_frame && can_focus_window) {
    ImGui::SetNextWindowFocus();
  }

  const bool tab_visible = ImGui::Begin(
      window_name.c_str(), tabs_frozen ? nullptr : &is_open, window_flags);
  if (is_active && select_active_this_frame) {
    if (ImGuiWindow *cur_win = ImGui::GetCurrentWindow();
        cur_win != nullptr && cur_win->DockNode != nullptr &&
        cur_win->TabId != 0) {
      cur_win->DockNode->SelectedTabId = cur_win->TabId;
      if (cur_win->DockNode->TabBar != nullptr) {
        cur_win->DockNode->TabBar->NextSelectedTabId = cur_win->TabId;
      }
    }
  }

  if (tab_visible) {
    if (!tabs_frozen && !select_active_this_frame &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        tab_manager_->getActiveTabIndex() != tab_index) {
      pending_active_tab_index_ = tab_index;
      user_focused_session_id_ = session.getID();
    }

    if (tab_manager_->getActiveTabIndex() == tab_index) {
      if (input_blocked_) {
        ImGui::BeginDisabled();
        renderLightingToolbar();
        ImGui::EndDisabled();
        map_panel_.clearContextMenuFlag();
        map_panel_.closeCardContextMenu();
        map_panel_.renderFrozenViewport(map_renderer);
      } else {
        renderLightingToolbar();
        if (rendering_manager && map_renderer) {
          if (auto *state = rendering_manager->getRenderState(session.getID())) {
            map_panel_.render(session.getMap(), *state, map_renderer, anim_ticks);
          } else {
            spdlog::error("Error: RenderState not found for session {}",
                          static_cast<int>(session.getID()));
            ImGui::TextColored(SC::DANGER,
                               "Error: RenderState not found for session %d",
                               static_cast<int>(session.getID()));
          }
        }

        if (map_panel_.shouldShowContextMenu()) {
          context_menu_.show(map_panel_.getContextMenuPosition());
          map_panel_.clearContextMenuFlag();
        }

        const UI::MapContextMenu::RenderContext menu_ctx{
            .document = &session,
            .history = &session,
            .clipboard = clipboard_,
            .brush_controller = brush_controller_,
            .pixel_perfect_active = selection_settings_ &&
                                    selection_settings_->use_pixel_perfect,
            .allow_search = true,
        };

        out_context_action = map_panel_.takePendingCardAction();
        const UI::MapContextAction card_action =
            map_panel_.renderCardContextMenu(UI::MapCardContextMenu::RenderContext{
                .document = menu_ctx.document,
                .brush_controller = menu_ctx.brush_controller,
                .allow_search = menu_ctx.allow_search,
            });
        if (std::holds_alternative<std::monostate>(out_context_action)) {
          out_context_action = card_action;
        }
        const UI::MapContextAction tile_action = context_menu_.render(menu_ctx);
        if (std::holds_alternative<std::monostate>(out_context_action)) {
          out_context_action = tile_action;
        }
      }
    } else {
      ImGui::TextDisabled("Click to activate this map");
    }
  }
  ImGui::End();

  if (pushed_colors > 0) {
    ImGui::PopStyleColor(pushed_colors);
  }

  if (!is_open) {
    if (on_close_requested_) {
      on_close_requested_(tab_index);
    } else {
      spdlog::error("MainWindow: close tab {} requested without deferred close "
                    "handler; ignoring mid-render close",
                    tab_index);
    }
    return false;
  }
  return true;
}

void MainWindow::renderIngamePreview(
    Domain::ChunkedMap *current_map, Rendering::MapRenderer *map_renderer,
    const Rendering::AnimationTicks *anim_ticks) {
  if (!view_settings_.show_ingame_box || !current_map || input_blocked_) {
    return;
  }

  const glm::vec2 vp_size = map_panel_.getViewportSize();
  Domain::Position cursor_pos =
      (vp_size.x > 0.0f && vp_size.y > 0.0f)
          ? map_panel_.screenToTile(map_panel_.getViewportPos() +
                                    vp_size * 0.5f)
          : map_panel_.getCameraCenter();

  if (tab_manager_ && tab_manager_->getActiveSession()) {
    const auto &selection =
        tab_manager_->getActiveSession()->getSelectionService();
    if (const auto first_pos = selection.getFirstPosition()) {
      cursor_pos = *first_pos;
    }
  }

  ingame_box_window_.render(current_map, map_renderer, view_settings_,
                            cursor_pos, &view_settings_.show_ingame_box,
                            anim_ticks);
}

UI::MapContextAction
MainWindow::renderEditor(Domain::ChunkedMap *current_map,
                         Rendering::RenderingManager *rendering_manager,
                         const Rendering::AnimationTicks *anim_ticks,
                         std::string_view status_baseline) {
  auto *map_renderer =
      rendering_manager ? rendering_manager->getRenderer() : nullptr;
  auto *sprite_manager =
      map_renderer ? map_renderer->getSpriteManager() : nullptr;
  context_menu_.setSpriteManager(sprite_manager);

  if (ImGui::BeginMainMenuBar()) {
    if (input_blocked_) {
      ImGui::BeginDisabled();
    }
    menu_bar_.render(input_blocked_);
    if (input_blocked_) {
      ImGui::EndDisabled();
    }
    ImGui::EndMainMenuBar();
  }

  // Reserve dock-safe bottom StatusBar via BeginViewportSideBar BEFORE
  // DockSpaceOverViewport so docked windows never overlap the bar.
  status_bar_.render(StatusBarContext{
      .feedback = feedback_service_,
      .baseline_text = status_baseline,
  });

  const ImGuiID dockspace_id =
      ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
  const ImGuiID map_dock_id = resolveMapTabDockNodeId(dockspace_id);

  std::optional<uint64_t> current_active_id;
  if (tab_manager_) {
    if (const auto *active_session = tab_manager_->getActiveSession()) {
      current_active_id = active_session->getID();
    }
  }
  const bool active_changed =
      (current_active_id != last_rendered_active_session_id_);
  last_rendered_active_session_id_ = current_active_id;
  const std::optional<uint64_t> prev_user_focused_id =
      std::exchange(user_focused_session_id_, std::nullopt);
  const bool was_user_focus = active_changed && current_active_id.has_value() &&
                              prev_user_focused_id == current_active_id;
  const bool select_active_this_frame =
      focus_active_tab_requested_ ||
      (active_changed && current_active_id.has_value() && !was_user_focus);
  focus_active_tab_requested_ = false;

  UI::MapContextAction context_action{};
  if (tab_manager_ && tab_manager_->getTabCount() > 0) {
    for (int i = 0; i < tab_manager_->getTabCount(); ++i) {
      auto *session = tab_manager_->getSession(i);
      if (!session) {
        continue;
      }
      if (!renderMapTab(i, *session, rendering_manager, map_renderer,
                        anim_ticks, static_cast<uint32_t>(map_dock_id),
                        select_active_this_frame, context_action)) {
        break;
      }
    }
  } else {
    prepareCentralMapWindow(map_dock_id);
    if (ImGui::Begin("Map", nullptr,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs |
                         ImGuiWindowFlags_NoSavedSettings)) {
      ImGui::TextDisabled("No maps open. Use File > New or File > Open.");
    }
    ImGui::End();
  }

  renderIngamePreview(current_map, map_renderer, anim_ticks);
  return context_action;
}

} // namespace MapEditor::Presentation
