#include "MainWindow.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClipboardService.h"
#include "Services/Map/EntityPropertyService.h"
#include "UI/Core/Theme.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <limits>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <vector>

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

} // namespace

MainWindow::MainWindow(Services::ViewSettings &view_settings,
                       UI::MapPanel &map_panel,
                       UI::IngameBoxWindow &ingame_box_window,
                       MenuBar &menu_bar, AppLogic::MapTabManager *tab_manager)
    : view_settings_(view_settings), map_panel_(map_panel),
      ingame_box_window_(ingame_box_window), menu_bar_(menu_bar),
      tab_manager_(tab_manager) {}

AppLogic::EditorSession *
MainWindow::resolveActiveSessionById(uint64_t session_id) const {
  if (!tab_manager_) {
    return nullptr;
  }
  auto *active = tab_manager_->getActiveSession();
  return (active && active->getID() == session_id) ? active : nullptr;
}

void MainWindow::openPropertiesDialog(Domain::Item *item,
                                      const Domain::Position &pos) {
  auto *session = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
  if (!item || !session || !session->getMap()) {
    return;
  }

  const uint64_t session_id = session->getID();
  const uint64_t item_id = item->getInstanceId();
  if (item_id == 0) {
    return;
  }

  const Domain::ItemType *item_type = item->getType();
  const Domain::Position *tele = item->getTeleportDestination();
  Services::Map::ItemPropertyEdit initial{
      .action_id = item->getActionId(),
      .unique_id = item->getUniqueId(),
      .count = item->getCount(),
      .charges = item->getCharges(),
      .tier = item->getTier(),
      .depot_id = item->getDepotId(),
      .fluid_type = item->getSubtype(),
      .text = item->getText(),
      .teleport_dest =
          tele ? std::optional<Domain::Position>{*tele} : std::nullopt,
      .door_id = item->getDoorId(),
  };

  const uint32_t raw_server_id = item->getServerId();
  const uint16_t clamped_server_id =
      raw_server_id <= std::numeric_limits<uint16_t>::max()
          ? static_cast<uint16_t>(raw_server_id)
          : uint16_t{0};

  properties_dialog_.open(UI::ItemPropertiesDialog::OpenArgs{
      .server_id = clamped_server_id,
      .container_volume = item_type ? item_type->volume : uint16_t{0},
      .is_stackable = item_type && item_type->isStackable(),
      .is_fluid = item_type &&
                  (item_type->isFluidContainer() || item_type->isSplash()),
      .is_depot = item_type && item_type->isDepot(),
      .is_door = item_type && item_type->isDoor(),
      .is_teleport = item_type && item_type->isTeleport(),
      .is_writable =
          item_type && (item_type->isWriteable() || item_type->isReadable()),
      .initial_values = std::move(initial),
      .on_apply =
          [this, session_id, pos,
           item_id](const Services::Map::ItemPropertyEdit &edit) {
            auto *active = resolveActiveSessionById(session_id);
            Domain::ChunkedMap *active_map = active ? active->getMap() : nullptr;
            if (!active || !active_map) {
              return Services::Map::EntityPropertyUpdateResult{
                  .applied = false, .target_missing = true};
            }
            return Services::Map::EntityPropertyService::applyItemProperties(
                *active_map, &active->getHistoryManager(), pos, item_id, edit);
          },
      .on_remove_container_item =
          [this, session_id, pos, item_id](size_t child_index) {
            auto *active = resolveActiveSessionById(session_id);
            Domain::ChunkedMap *active_map = active ? active->getMap() : nullptr;
            if (!active || !active_map) {
              return Services::Map::EntityPropertyUpdateResult{
                  .applied = false, .target_missing = true};
            }
            const auto result =
                Services::Map::EntityPropertyService::removeContainerItem(
                    *active_map, &active->getHistoryManager(), pos, item_id,
                    child_index);
            if (result.applied) {
              const std::array<Domain::Position, 1> pos_list = {pos};
              active->notifyTilesMutated(pos_list);
            }
            return result;
          },
      .read_container_slots =
          [this, session_id, pos, item_id](
              std::vector<UI::ItemPropertiesDialog::ContainerSlotView> &out) {
            const auto *active = resolveActiveSessionById(session_id);
            const Domain::Item *live =
                active ? Services::Map::EntityPropertyService::findItem(
                             active->getMap(), pos, item_id)
                       : nullptr;
            if (!live) {
              return;
            }
            for (const auto &child : live->getContainerItems()) {
              if (!child) {
                continue;
              }
              const Domain::ItemType *child_type = child->getType();
              const std::optional<uint16_t> sub =
                  (child_type && (child_type->isStackable() ||
                                  child_type->isFluidContainer() ||
                                  child_type->isSplash()))
                      ? std::optional<uint16_t>{child->getSubtype()}
                      : std::nullopt;
              const uint32_t child_raw_id = child->getServerId();
              const uint16_t child_server_id =
                  child_raw_id <= std::numeric_limits<uint16_t>::max()
                      ? static_cast<uint16_t>(child_raw_id)
                      : uint16_t{0};
              out.push_back(UI::ItemPropertiesDialog::ContainerSlotView{
                  .server_id = child_server_id,
                  .type = child_type,
                  .subtype = sub,
              });
            }
          },
      .is_target_alive =
          [this, session_id, pos, item_id]() {
            const auto *active = resolveActiveSessionById(session_id);
            return active && Services::Map::EntityPropertyService::isItemAlive(
                                 active->getMap(), pos, item_id);
          },
      .on_saved =
          [this, session_id, pos]() {
            if (auto *active = resolveActiveSessionById(session_id)) {
              const std::array<Domain::Position, 1> pos_list = {pos};
              active->notifyTilesMutated(pos_list);
            }
            Presentation::showSuccess("Item properties saved!");
          },
  });
}

void MainWindow::openSpawnPropertiesDialog(Domain::Spawn *spawn,
                                           const Domain::Position &pos) {
  auto *session = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
  Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
  if (!spawn || !session || !map) {
    return;
  }

  const uint64_t session_id = session->getID();
  const uint64_t spawn_id = spawn->getInstanceId();
  if (spawn_id == 0) {
    return;
  }
  const bool show_npc_radius =
      map->getFormatProfile().usesSplitSpawns() || spawn->npc_radius > 0;

  spawn_properties_dialog_.open(UI::SpawnPropertiesDialog::OpenArgs{
      .position = pos,
      .initial_radius = spawn->radius,
      .initial_npc_radius = spawn->npc_radius,
      .show_npc_radius = show_npc_radius,
      .has_monsters = spawn->hasMonsters(),
      .has_npcs = spawn->hasNpcs(),
      .on_apply =
          [this, session_id, pos,
           spawn_id](const Services::Map::SpawnPropertyEdit &edit) {
            auto *active = resolveActiveSessionById(session_id);
            Domain::ChunkedMap *active_map = active ? active->getMap() : nullptr;
            if (!active || !active_map) {
              return Services::Map::EntityPropertyUpdateResult{
                  .applied = false, .target_missing = true};
            }
            return Services::Map::EntityPropertyService::applySpawnProperties(
                *active_map, &active->getHistoryManager(), pos, spawn_id, edit);
          },
      .is_target_alive =
          [this, session_id, pos, spawn_id]() {
            const auto *active = resolveActiveSessionById(session_id);
            return active && Services::Map::EntityPropertyService::isSpawnAlive(
                                 active->getMap(), pos, spawn_id);
          },
      .on_saved =
          [this, session_id, pos]() {
            if (auto *active = resolveActiveSessionById(session_id)) {
              const std::array<Domain::Position, 1> pos_list = {pos};
              active->notifyTilesMutated(pos_list);
            }
          },
  });
}

void MainWindow::openCreaturePropertiesDialog(
    Domain::Creature *creature, const std::string &name,
    const Domain::Position &creature_pos) {
  auto *session = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
  if (!creature || !session || !session->getMap()) {
    return;
  }

  const uint64_t session_id = session->getID();
  const uint64_t creature_id = creature->getInstanceId();
  if (creature_id == 0) {
    return;
  }

  creature_properties_dialog_.open(UI::CreaturePropertiesDialog::OpenArgs{
      .creature_name = name,
      .position = creature_pos,
      .initial_spawn_time = creature->spawn_time,
      .initial_direction = creature->direction,
      .on_apply =
          [this, session_id, creature_pos,
           creature_id](const Services::Map::CreaturePropertyEdit &edit) {
            auto *active = resolveActiveSessionById(session_id);
            Domain::ChunkedMap *active_map = active ? active->getMap() : nullptr;
            if (!active || !active_map) {
              return Services::Map::EntityPropertyUpdateResult{
                  .applied = false, .target_missing = true};
            }
            return Services::Map::EntityPropertyService::applyCreatureProperties(
                *active_map, &active->getHistoryManager(), creature_pos,
                creature_id, edit);
          },
      .is_target_alive =
          [this, session_id, creature_pos, creature_id]() {
            const auto *active = resolveActiveSessionById(session_id);
            return active &&
                   Services::Map::EntityPropertyService::isCreatureAlive(
                       active->getMap(), creature_pos, creature_id);
          },
      .on_saved =
          [this, session_id, creature_pos]() {
            if (auto *active = resolveActiveSessionById(session_id)) {
              const std::array<Domain::Position, 1> pos_list = {creature_pos};
              active->notifyTilesMutated(pos_list);
            }
          },
  });
}

void MainWindow::closeAllPropertiesDialogs() {
  properties_dialog_.close();
  spawn_properties_dialog_.close();
  creature_properties_dialog_.close();
}

void MainWindow::renderLightingToolbar() {
  ImGui::Checkbox("Enable Lighting", &view_settings_.map_lighting_enabled);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0f);
  if (ImGui::SliderInt("##srv_int", &view_settings_.map_server_light_intensity,
                       0, 255)) {
    view_settings_.map_ambient_light = view_settings_.map_server_light_intensity;
  }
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

bool MainWindow::renderMapTab(int tab_index, AppLogic::EditorSession &session,
                              Rendering::RenderingManager *rendering_manager,
                              Rendering::MapRenderer *map_renderer,
                              const Rendering::AnimationTicks *anim_ticks) {
  std::array<char, 128> window_name_buf{};
  const auto name_res = std::format_to_n(
      window_name_buf.data(), window_name_buf.size() - 1, "{}###MapSession{}",
      session.getDisplayName(), session.getID());
  *name_res.out = '\0';

  bool is_open = true;
  const ImGuiWindowFlags window_flags =
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs;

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

  if (ImGui::Begin(window_name_buf.data(), &is_open, window_flags)) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        tab_manager_->getActiveTabIndex() != tab_index) {
      tab_manager_->setActiveTab(tab_index);
    }

    if (tab_manager_->getActiveTabIndex() == tab_index) {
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

      context_menu_.render(
          &session, clipboard_,
          [this](Domain::Item *item, const Domain::Position &pos) {
            openPropertiesDialog(item, pos);
          },
          [this](const Domain::Position &dest) {
            map_panel_.setCameraCenter(dest);
          });

      properties_dialog_.render();
      spawn_properties_dialog_.render();
      creature_properties_dialog_.render();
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
  if (!view_settings_.show_ingame_box || !current_map) {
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

void MainWindow::renderEditor(Domain::ChunkedMap *current_map,
                              Rendering::RenderingManager *rendering_manager,
                              const Rendering::AnimationTicks *anim_ticks) {
  auto *map_renderer =
      rendering_manager ? rendering_manager->getRenderer() : nullptr;
  auto *sprite_manager =
      map_renderer ? map_renderer->getSpriteManager() : nullptr;
  properties_dialog_.setSpriteManager(sprite_manager);
  context_menu_.setSpriteManager(sprite_manager);

  if (ImGui::BeginMainMenuBar()) {
    menu_bar_.render();
    ImGui::EndMainMenuBar();
  }

  ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());

  if (tab_manager_ && tab_manager_->getTabCount() > 0) {
    for (int i = 0; i < tab_manager_->getTabCount(); ++i) {
      auto *session = tab_manager_->getSession(i);
      if (!session) {
        continue;
      }
      if (!renderMapTab(i, *session, rendering_manager, map_renderer,
                        anim_ticks)) {
        break;
      }
    }
  } else {
    if (ImGui::Begin("Map")) {
      ImGui::TextDisabled("No maps open. Use File > New or File > Open.");
    }
    ImGui::End();
  }

  renderIngamePreview(current_map, map_renderer, anim_ticks);
}

} // namespace MapEditor::Presentation
