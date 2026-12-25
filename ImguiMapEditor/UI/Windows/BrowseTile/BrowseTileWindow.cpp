#include "BrowseTileWindow.h"

#include "Application/EditorSession.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/Theme.h"
#include "UI/Windows/BrowseTile/ItemsListRenderer.h"
#include "UI/Windows/BrowseTile/SpawnCreatureRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <memory>
#include <string>

namespace SC = SemanticColors;

namespace MapEditor::UI {

BrowseTileWindow::BrowseTileWindow() = default;

BrowseTileWindow::~BrowseTileWindow() = default;

void BrowseTileWindow::setMap(Domain::ChunkedMap *map,
                              Services::ClientDataService *clientData,
                              Services::SpriteManager *spriteManager) {
  map_ = map;
  client_data_ = clientData;
  sprite_manager_ = spriteManager;

  if (!map) {
    setSelection(nullptr);
  }

  ensureRenderersInitialized();
}

void BrowseTileWindow::setSession(AppLogic::EditorSession *session) {
  session_ = session;
  ensureRenderersInitialized();
}

void BrowseTileWindow::setSelection(
    const Services::Selection::SelectionService *selection) {
  selection_ = selection;
}

void BrowseTileWindow::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *techItems) {
  technical_items_ = techItems;
  if (items_list_renderer_) {
    items_list_renderer_->setTechnicalItemContext(client_data_, technical_items_);
  }
}

void BrowseTileWindow::saveState(AppLogic::EditorSession &session) {
  session.getBrowseTileState().is_open = visible_;
}

void BrowseTileWindow::restoreState(const AppLogic::EditorSession &session) {
  visible_ = session.getBrowseTileState().is_open;
}

void BrowseTileWindow::selectItemByServerId(uint16_t server_id) {
  if (!current_tile_) {
    return;
  }

  int display_index = 0;

  if (current_tile_->hasGround()) {
    if (current_tile_->getGround()->getServerId() == server_id) {
      selected_index_ = display_index;
      spawn_selected_ = false;
      creature_selected_ = false;
      return;
    }
    ++display_index;
  }

  for (const auto &item_ptr : current_tile_->getItems()) {
    if (item_ptr && item_ptr->getServerId() == server_id) {
      selected_index_ = display_index;
      spawn_selected_ = false;
      creature_selected_ = false;
      return;
    }
    ++display_index;
  }
}

void BrowseTileWindow::selectSpawn() {
  if (!current_tile_ || !current_tile_->hasSpawn()) {
    return;
  }
  spawn_selected_ = true;
  creature_selected_ = false;
  selected_index_ = -1;
}

void BrowseTileWindow::selectCreature() {
  if (!current_tile_ || !current_tile_->hasCreature()) {
    return;
  }
  creature_selected_ = true;
  spawn_selected_ = false;
  selected_index_ = -1;
}

void BrowseTileWindow::refreshFromSelection() {
  current_tile_ = nullptr;
  current_pos_ = {};

  if (!selection_ || !map_ || selection_->getUniqueTileCount() != 1u) {
    return;
  }

  const auto first_pos = selection_->getFirstPosition();
  if (!first_pos.has_value()) {
    return;
  }

  current_pos_ = *first_pos;
  current_tile_ = map_->getTile(current_pos_);
}

Domain::Item *BrowseTileWindow::getSelectedItem() {
  if (!current_tile_ || selected_index_ < 0 || !map_) {
    return nullptr;
  }

  Domain::Tile *mutable_tile = map_->getTile(current_pos_);
  if (!mutable_tile) {
    return nullptr;
  }

  int index = 0;
  if (mutable_tile->hasGround()) {
    if (selected_index_ == index) {
      return mutable_tile->getGround();
    }
    ++index;
  }

  const size_t stack_index = static_cast<size_t>(selected_index_ - index);
  if (stack_index < mutable_tile->getItemCount()) {
    return mutable_tile->getItem(stack_index);
  }

  return nullptr;
}

void BrowseTileWindow::handleToolbarAction(BrowseTile::ToolbarAction action,
                                           const Domain::Item *toolbar_item) {
  if (action == BrowseTile::ToolbarAction::SelectRaw && toolbar_item &&
      on_select_raw_) {
    if (!toolbar_item->isInvalidOtbmItem()) {
      const uint32_t raw_sid = toolbar_item->getServerId();
      if (raw_sid != 0 && raw_sid <= 0xFFFFu) {
        on_select_raw_(static_cast<uint16_t>(raw_sid));
      }
    }
    return;
  }

  if (action == BrowseTile::ToolbarAction::SwitchDoor && toolbar_item &&
      on_switch_door_) {
    (void)on_switch_door_(current_pos_, toolbar_item);
    return;
  }

  const bool delete_spawn = (action == BrowseTile::ToolbarAction::DeleteSpawn);
  const bool delete_creature =
      (action == BrowseTile::ToolbarAction::DeleteCreature);
  if ((!delete_spawn && !delete_creature) || !session_ || !map_) {
    return;
  }

  const auto kind = delete_spawn ? Services::Map::TileEntityKind::Spawn
                                 : Services::Map::TileEntityKind::Creature;
  if (Services::Map::EntityPropertyService::deleteTileEntity(
          *map_, &session_->getHistoryManager(),
          &session_->getSelectionService(), current_pos_, kind)) {
    const std::array<Domain::Position, 1> pos_list = {current_pos_};
    session_->notifyTilesMutated(pos_list);
    if (delete_spawn) {
      spawn_selected_ = false;
    } else {
      creature_selected_ = false;
    }
  }
}

void BrowseTileWindow::renderItemsColumn() {
  const Domain::Item *toolbar_item = getSelectedItem();
  BrowseTile::ToolbarFlags tb_flags;
  const uint32_t raw_sid = toolbar_item ? toolbar_item->getServerId() : 0u;
  tb_flags.can_select_raw = toolbar_item != nullptr &&
                            static_cast<bool>(on_select_raw_) &&
                            !toolbar_item->isInvalidOtbmItem() &&
                            raw_sid != 0u && raw_sid <= 0xFFFFu;
  if (toolbar_item && can_switch_door_ && on_switch_door_) {
    tb_flags.can_switch_door = can_switch_door_(current_pos_, toolbar_item);
    if (tb_flags.can_switch_door && get_door_open_state_) {
      tb_flags.door_is_open =
          get_door_open_state_(current_pos_, toolbar_item).value_or(false);
    }
  }

  const auto action = items_list_renderer_->renderToolbar(
      current_tile_, current_pos_, selected_index_, spawn_selected_,
      creature_selected_, tb_flags);
  handleToolbarAction(action, toolbar_item);

  constexpr float kSpawnCreatureReserved = 140.0f;
  const float available = ImGui::GetContentRegionAvail().y;
  const float list_height = std::max(50.0f, available - kSpawnCreatureReserved);

  ImGui::BeginChild("ItemsList", ImVec2(0, list_height), true);
  items_list_renderer_->render(current_tile_, current_pos_, selected_index_,
                               spawn_selected_, creature_selected_);
  ImGui::EndChild();

  items_list_renderer_->checkDragOutDeletion(current_tile_, current_pos_,
                                             selected_index_);
  spawn_creature_renderer_->render(current_tile_, spawn_selected_,
                                   creature_selected_, selected_index_);
}

void BrowseTileWindow::renderPropertiesColumn() {
  renderTileProperties();

  ImGui::Spacing();
  ImGui::Separator();

  Domain::Item *selected_item = getSelectedItem();
  Domain::Spawn *spawn = nullptr;
  Domain::Creature *creature = nullptr;
  if (map_) {
    if (Domain::Tile *mutable_tile = map_->getTile(current_pos_)) {
      if (spawn_selected_) {
        spawn = mutable_tile->getSpawn();
      }
      if (creature_selected_) {
        creature = mutable_tile->getCreature();
      }
    }
  }

  const uint32_t otbm_version = map_ ? map_->getVersion().otbm_version : 0;
  property_renderer_.setContext(selected_item, spawn, creature, otbm_version,
                                sprite_manager_,
                                map_ ? map_->getWidth() : 65535,
                                map_ ? map_->getHeight() : 65535, map_);

  if (selected_item || spawn || creature) {
    ImGui::Text("%s", property_renderer_.getPanelName());
    ImGui::Separator();
  }

  Services::Map::EntityPropertyService::ScopedTilePropertyTransaction tx(
      map_, session_ ? &session_->getHistoryManager() : nullptr, current_pos_);
  property_renderer_.setBeforeApplyCallback([&]() {
    tx.begin(std::format("Edit {} properties", property_renderer_.getPanelName()));
  });
  property_renderer_.render();
  property_renderer_.setBeforeApplyCallback(nullptr);

  if (property_renderer_.consumeApplied()) {
    (void)tx.commit();
    if (session_) {
      const std::array<Domain::Position, 1> pos_list = {current_pos_};
      session_->notifyTilesMutated(pos_list);
    }
  } else {
    tx.cancel();
  }
}

void BrowseTileWindow::renderFooter() const {
  size_t item_count = current_tile_->hasGround() ? 1 : 0;
  item_count += current_tile_->getItemCount();

  if (current_tile_->isHouseTile()) {
    ImGui::Text("Count %zu, Pos: %d,%d,%d | House: %u", item_count,
                current_pos_.x, current_pos_.y, current_pos_.z,
                current_tile_->getHouseId());
  } else {
    ImGui::Text("Count %zu, Pos: %d,%d,%d | House: none", item_count,
                current_pos_.x, current_pos_.y, current_pos_.z);
  }
}

void BrowseTileWindow::render(bool *p_visible) {
  if (p_visible) {
    visible_ = *p_visible;
  }

  bool *vis_ptr = p_visible ? p_visible : &visible_;
  if (p_visible && !*p_visible) {
    return;
  }

  if (!ImGui::Begin("Browse Tile", vis_ptr, ImGuiWindowFlags_None)) {
    ImGui::End();
    return;
  }

  visible_ = *vis_ptr;
  refreshFromSelection();

  if (!current_tile_) {
    const ImVec2 content_size = ImGui::GetContentRegionAvail();
    const float text_width =
        ImGui::CalcTextSize("Select a single tile to browse").x;
    ImGui::SetCursorPosX((content_size.x - text_width) * 0.5f);
    ImGui::SetCursorPosY(content_size.y * 0.5f);
    ImGui::TextDisabled("Select a single tile to browse");
    visible_ = *vis_ptr;
    ImGui::End();
    return;
  }

  ensureRenderersInitialized();

  const float footer_height = ImGui::GetTextLineHeightWithSpacing() + 4.0f;
  const float available_height =
      std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);

  ImGui::BeginChild("TableArea", ImVec2(0, available_height), false);
  if (ImGui::BeginTable("BrowseTileTable", 2,
                        ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerV)) {
    ImGui::TableSetupColumn("Items", ImGuiTableColumnFlags_WidthStretch, 0.5f);
    ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch,
                            0.5f);
    ImGui::TableHeadersRow();

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    renderItemsColumn();

    ImGui::TableSetColumnIndex(1);
    renderPropertiesColumn();

    ImGui::EndTable();
  }
  ImGui::EndChild();

  renderFooter();

  visible_ = *vis_ptr;
  ImGui::End();
}

void BrowseTileWindow::renderTileProperties() {
  Domain::TileFlag flags = current_tile_->getFlags();
  const ImVec4 green = SC::SAVED;
  const ImVec4 red = SC::DANGER;
  const float btn_side = ImGui::GetFrameHeight();
  const ImVec2 btn_size(btn_side, btn_side);
  const bool has_ground = current_tile_->hasGround();
  const bool is_house_tile = current_tile_->isHouseTile();

  auto draw_flag_toggle = [&](const char *id, const char *icon,
                              Domain::TileFlag flag, const char *label) {
    const bool active = Domain::hasFlag(flags, flag);
    const bool house_pz_locked =
        active && flag == Domain::TileFlag::ProtectionZone && is_house_tile;
    const bool can_toggle =
        map_ && session_ && (active ? !house_pz_locked : has_ground);
    ImGui::PushID(id);
    if (!can_toggle) {
      ImGui::BeginDisabled();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, active ? green : red);
    if (ImGui::Button(icon, btn_size) && can_toggle) {
      if (const auto updated_flags =
              Services::Map::EntityPropertyService::toggleTileFlag(
                  *map_, &session_->getHistoryManager(), current_pos_, flag,
                  label)) {
        const std::array<Domain::Position, 1> pos_arr = {current_pos_};
        session_->notifyTilesMutated(pos_arr);
        flags = *updated_flags;
      }
    }
    ImGui::PopStyleColor();
    if (!can_toggle) {
      ImGui::EndDisabled();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      const char *hint = can_toggle        ? " (click to toggle)"
                         : house_pz_locked ? " (required by house tile)"
                                           : " (requires ground)";
      ImGui::SetTooltip("%s: %s%s", label, active ? "Yes" : "No", hint);
    }
    ImGui::PopID();
  };

  ImGui::Spacing();
  draw_flag_toggle("pz", ICON_FA_SHIELD, Domain::TileFlag::ProtectionZone,
                   "Protection Zone");
  ImGui::SameLine();
  draw_flag_toggle("nopvp", ICON_FA_HAND, Domain::TileFlag::NoPvp, "No PvP");
  ImGui::SameLine();
  draw_flag_toggle("nologout", ICON_FA_DOOR_CLOSED, Domain::TileFlag::NoLogout,
                   "No Logout");
  ImGui::SameLine();
  draw_flag_toggle("pvp", ICON_FA_SKULL, Domain::TileFlag::PvpZone, "PvP Zone");

  if (current_tile_->isHouseTile()) {
    ImGui::Text("House: %u", current_tile_->getHouseId());
  } else {
    ImGui::TextDisabled("House: none");
  }
}

void BrowseTileWindow::ensureRenderersInitialized() {
  if (!items_list_renderer_) {
    items_list_renderer_ = std::make_unique<BrowseTile::ItemsListRenderer>(
        map_, sprite_manager_, session_);
  } else {
    items_list_renderer_->setContext(map_, sprite_manager_, session_);
  }
  items_list_renderer_->setTechnicalItemContext(client_data_, technical_items_);

  if (!spawn_creature_renderer_) {
    spawn_creature_renderer_ =
        std::make_unique<BrowseTile::SpawnCreatureRenderer>(sprite_manager_,
                                                            client_data_);
  } else {
    spawn_creature_renderer_->setContext(sprite_manager_, client_data_);
  }
}

} // namespace MapEditor::UI
