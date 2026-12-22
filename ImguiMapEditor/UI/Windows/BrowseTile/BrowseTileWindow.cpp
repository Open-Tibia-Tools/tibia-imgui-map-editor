#include "BrowseTileWindow.h"
#include "UI/Core/Theme.h"
#include "Application/EditorSession.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Tile/CreatureSpriteHelper.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "UI/Windows/BrowseTile/ItemsListRenderer.h"
#include "UI/Windows/BrowseTile/SpawnCreatureRenderer.h"
#include <cmath>
#include <imgui.h>
#include <map>
#include <spdlog/spdlog.h>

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

  // Clear selection if map changed
  if (!map) {
    setSelection(nullptr);
  }

  ensureRenderersInitialized();
}

void BrowseTileWindow::setSession(AppLogic::EditorSession *session) {
  session_ = session;
  ensureRenderersInitialized();
}

void BrowseTileWindow::setSelection(const Services::Selection::SelectionService *selection) {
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
  if (!current_tile_)
    return;

  int display_index = 0;

  // Check ground
  if (current_tile_->hasGround()) {
    if (current_tile_->getGround()->getServerId() == server_id) {
      selected_index_ = display_index;
      spawn_selected_ = false;
      creature_selected_ = false;
      return;
    }
    display_index++;
  }

  // Check stacked items
  for (const auto &item_ptr : current_tile_->getItems()) {
    if (item_ptr && item_ptr->getServerId() == server_id) {
      selected_index_ = display_index;
      spawn_selected_ = false;
      creature_selected_ = false;
      return;
    }
    display_index++;
  }
}

void BrowseTileWindow::selectSpawn() {
  if (!current_tile_ || !current_tile_->hasSpawn())
    return;
  spawn_selected_ = true;
  creature_selected_ = false;
  selected_index_ = -1;
}

void BrowseTileWindow::selectCreature() {
  if (!current_tile_ || !current_tile_->hasCreature())
    return;
  creature_selected_ = true;
  spawn_selected_ = false;
  selected_index_ = -1;
}

void BrowseTileWindow::refreshFromSelection() {
  current_tile_ = nullptr;
  current_pos_ = {};

  if (!selection_ || !map_) {
    return;
  }

  // Only show if exactly one tile is selected
  auto positions = selection_->getPositions();
  if (positions.size() != 1) {
    return;
  }

  current_pos_ = positions[0];
  current_tile_ = map_->getTile(current_pos_);
}

Domain::Item *BrowseTileWindow::getSelectedItem() {
  if (!current_tile_ || selected_index_ < 0 || !map_)
    return nullptr;

  // Get mutable tile instead of using const_cast
  Domain::Tile *mutable_tile = map_->getTile(current_pos_);
  if (!mutable_tile)
    return nullptr;

  int index = 0;

  // Ground item at index 0
  if (mutable_tile->hasGround()) {
    if (selected_index_ == index) {
      return mutable_tile->getGround();
    }
    index++;
  }

  // Stacked items
  size_t stack_index = static_cast<size_t>(selected_index_ - index);
  if (stack_index < mutable_tile->getItemCount()) {
    return mutable_tile->getItem(stack_index);
  }

  return nullptr;
}

void BrowseTileWindow::render(bool *p_visible) {
  if (p_visible) visible_ = *p_visible;

  bool* vis_ptr = p_visible ? p_visible : &visible_;

  if (p_visible && !*p_visible) return;

  ImGuiWindowFlags flags = ImGuiWindowFlags_None;
  if (!ImGui::Begin("Browse Tile", vis_ptr, flags)) {
    ImGui::End();
    return;
  }

  visible_ = *vis_ptr;

  // Refresh tile from selection each frame
  refreshFromSelection();

  if (!current_tile_) {
    ImVec2 content_size = ImGui::GetContentRegionAvail();
    float text_width = ImGui::CalcTextSize("Select a single tile to browse").x;
    ImGui::SetCursorPosX((content_size.x - text_width) * 0.5f);
    ImGui::SetCursorPosY(content_size.y * 0.5f);
    ImGui::TextDisabled("Select a single tile to browse");
    visible_ = *vis_ptr;
    ImGui::End();
    return;
  }

  // Ensure renderers are initialized (defensive)
  ensureRenderersInitialized();

  // Reserve space for footer only
  float footer_height = ImGui::GetTextLineHeightWithSpacing() + 4.0f;
  float available_height = ImGui::GetContentRegionAvail().y - footer_height;
  if (available_height < 100.0f)
    available_height = 100.0f;

  // Wrap table in child to constrain height
  ImGui::BeginChild("TableArea", ImVec2(0, available_height), false);

  // Use a table for clean two-column layout
  if (ImGui::BeginTable("BrowseTileTable", 2,
                        ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerV)) {
    ImGui::TableSetupColumn("Items", ImGuiTableColumnFlags_WidthStretch, 0.5f);
    ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch,
                            0.5f);
    ImGui::TableHeadersRow();

    ImGui::TableNextRow();

    // LEFT COLUMN: Items + Spawn/Creature
    ImGui::TableSetColumnIndex(0);
    {
      // Toolbar - handle returned actions
      const Domain::Item *toolbar_item = getSelectedItem();
      BrowseTile::ToolbarFlags tb_flags;
      tb_flags.can_select_raw = toolbar_item != nullptr && static_cast<bool>(on_select_raw_);
      if (toolbar_item && can_switch_door_ && on_switch_door_) {
        tb_flags.can_switch_door = can_switch_door_(current_pos_, toolbar_item);
        if (tb_flags.can_switch_door && get_door_open_state_) {
          tb_flags.door_is_open =
              get_door_open_state_(current_pos_, toolbar_item).value_or(false);
        }
      }
      auto action = items_list_renderer_->renderToolbar(
          current_tile_, current_pos_, selected_index_, spawn_selected_,
          creature_selected_, tb_flags);

      if (action == BrowseTile::ToolbarAction::SelectRaw && toolbar_item &&
          on_select_raw_) {
        on_select_raw_(static_cast<uint16_t>(toolbar_item->getServerId()));
      } else if (action == BrowseTile::ToolbarAction::SwitchDoor &&
                 toolbar_item && on_switch_door_) {
        if (on_switch_door_(current_pos_, toolbar_item) && session_) {
          session_->setModified(true);
        }
      }

      // Handle spawn/creature deletion (delegated from ItemsListRenderer)
      if (action == BrowseTile::ToolbarAction::DeleteSpawn && session_ &&
          map_) {
        auto &hm = session_->getHistoryManager();
        auto &selection = session_->getSelectionService();
        hm.beginOperation("Delete spawn", Domain::History::ActionType::Other, &selection);
        hm.recordTileBefore(current_pos_, current_tile_);

        Domain::Tile *mutable_tile = map_->getTile(current_pos_);
        const bool had_spawn = mutable_tile && mutable_tile->hasSpawn();
        if (mutable_tile) {
          mutable_tile->setSpawn(nullptr);
          mutable_tile->markDirty();
        }
        selection.removeEntity(Domain::Selection::EntityId{
            current_pos_, Domain::Selection::EntityType::Spawn, 0});
        if (had_spawn) {
          map_->notifySpawnChange(current_pos_, false);
        }
        map_->markChanged();

        hm.endOperation(map_, &selection);
        const Domain::Position pos_list[1] = {current_pos_};
        session_->notifyTilesMutated(pos_list);
        spawn_selected_ = false;
      } else if (action == BrowseTile::ToolbarAction::DeleteCreature &&
                 session_ && map_) {
        auto &hm = session_->getHistoryManager();
        auto &selection = session_->getSelectionService();
        hm.beginOperation("Delete creature",
                          Domain::History::ActionType::Other, &selection);
        hm.recordTileBefore(current_pos_, current_tile_);

        Domain::Tile *mutable_tile = map_->getTile(current_pos_);
        if (mutable_tile) {
          mutable_tile->setCreature(nullptr);
          mutable_tile->markDirty();
        }
        selection.removeEntity(Domain::Selection::EntityId{
            current_pos_, Domain::Selection::EntityType::Creature, 0});
        map_->markChanged();

        hm.endOperation(map_, &selection);
        const Domain::Position pos_list[1] = {current_pos_};
        session_->notifyTilesMutated(pos_list);
        creature_selected_ = false;
      }

      // Reserve fixed height for Spawn/Creature box (64px images + labels +
      // padding)
      float spawn_creature_reserved = 140.0f;

      // Items list in scrollable child - leave space for spawn/creature box
      float available = ImGui::GetContentRegionAvail().y;
      float list_height = available - spawn_creature_reserved;
      if (list_height < 50.0f)
        list_height = 50.0f;

      ImGui::BeginChild("ItemsList", ImVec2(0, list_height), true);
      items_list_renderer_->render(current_tile_, current_pos_, selected_index_,
                                   spawn_selected_, creature_selected_);
      ImGui::EndChild();

      // Check if user dragged an item out of the window (must be done in parent
      // context after EndChild)
      items_list_renderer_->checkDragOutDeletion(current_tile_, current_pos_,
                                                 selected_index_);

      // ========== SPAWN/CREATURE BOX ==========
      spawn_creature_renderer_->render(current_tile_, spawn_selected_,
                                       creature_selected_, selected_index_);
    }

    // RIGHT COLUMN: Properties
    ImGui::TableSetColumnIndex(1);
    {
      renderTileProperties();

      ImGui::Spacing();
      ImGui::Separator();

      // Dynamic Properties Panel
      Domain::Item *selected_item = getSelectedItem();

      // Get mutable spawn/creature for property editing via mutable tile
      Domain::Spawn *spawn = nullptr;
      Domain::Creature *creature = nullptr;
      if (map_ && spawn_selected_) {
        if (Domain::Tile *mutable_tile = map_->getTile(current_pos_)) {
          spawn = mutable_tile->getSpawn();
        }
      }
      if (map_ && creature_selected_) {
        if (Domain::Tile *mutable_tile = map_->getTile(current_pos_)) {
          creature = mutable_tile->getCreature();
        }
      }

      uint32_t otbm_version = map_ ? map_->getVersion().otbm_version : 0;

      property_renderer_.setContext(selected_item, spawn, creature,
                                    otbm_version, sprite_manager_,
                                    map_ ? map_->getWidth() : 65535,
                                    map_ ? map_->getHeight() : 65535, map_);

      // Show panel header if something is selected
      if (selected_item || spawn || creature) {
        ImGui::Text("%s", property_renderer_.getPanelName());
        ImGui::Separator();
      }

      bool history_opened = false;
      property_renderer_.setBeforeApplyCallback([&]() {
        if (map_ && session_) {
          if (Domain::Tile *mut_tile = map_->getTile(current_pos_)) {
            auto &history = session_->getHistoryManager();
            history.beginOperation(
                std::string("Edit ") + property_renderer_.getPanelName() + " properties",
                Domain::History::ActionType::Properties, nullptr);
            history.recordTileBefore(current_pos_, mut_tile);
            history_opened = true;
          }
        }
      });
      property_renderer_.render();
      property_renderer_.setBeforeApplyCallback(nullptr);
      if (property_renderer_.consumeApplied()) {
        if (map_) {
          if (Domain::Tile *mutable_tile = map_->getTile(current_pos_)) {
            mutable_tile->markDirty();
          }
          map_->markChanged();
        }
        if (history_opened && session_ && map_) {
          session_->getHistoryManager().endOperation(map_, nullptr);
        }
        if (session_) {
          const Domain::Position pos_list[1] = {current_pos_};
          session_->notifyTilesMutated(pos_list);
        }
      } else if (history_opened && session_) {
        session_->getHistoryManager().cancelOperation();
      }
    }

    ImGui::EndTable();
  }
  ImGui::EndChild();

  // Footer with count, position, and house info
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

  visible_ = *vis_ptr;
  ImGui::End();
}

void BrowseTileWindow::renderTileProperties() {
  Domain::TileFlag flags = current_tile_->getFlags();
  const ImVec4 green = SC::SAVED;
  const ImVec4 red = SC::DANGER;
  const float btnSide = ImGui::GetFrameHeight();
  const ImVec2 btnSize(btnSide, btnSide);
  const bool hasGround = current_tile_->hasGround();
  const bool isHouseTile = current_tile_->isHouseTile();

  auto drawFlagToggle = [&](const char *id, const char *icon,
                            Domain::TileFlag flag, const char *label) {
    const bool active = Domain::hasFlag(flags, flag);
    const bool housePzLocked =
        active && flag == Domain::TileFlag::ProtectionZone && isHouseTile;
    const bool canToggle =
        map_ && session_ && (active ? !housePzLocked : hasGround);
    ImGui::PushID(id);
    if (!canToggle) ImGui::BeginDisabled();
    ImGui::PushStyleColor(ImGuiCol_Text, active ? green : red);
    if (ImGui::Button(icon, btnSize) && canToggle) {
      if (Domain::Tile *mutTile = map_->getTile(current_pos_)) {
        auto &history = session_->getHistoryManager();
        history.beginOperation(std::string("Toggle ") + label,
                               Domain::History::ActionType::Properties, nullptr);
        history.recordTileBefore(current_pos_, mutTile);
        if (active) {
          mutTile->removeFlag(flag);
          mutTile->setZoneBrushId(flag, Brushes::InvalidBrushId);
        } else {
          mutTile->addFlag(flag);
        }
        map_->markChanged();
        history.endOperation(map_, nullptr);
        const Domain::Position posArr[1] = {current_pos_};
        session_->notifyTilesMutated(posArr);
        flags = mutTile->getFlags();
      }
    }
    ImGui::PopStyleColor();
    if (!canToggle) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      const char *hint = canToggle ? " (click to toggle)"
                         : housePzLocked ? " (required by house tile)"
                                         : " (requires ground)";
      ImGui::SetTooltip("%s: %s%s", label, active ? "Yes" : "No", hint);
    }
    ImGui::PopID();
  };

  ImGui::Spacing();
  drawFlagToggle("pz", ICON_FA_SHIELD, Domain::TileFlag::ProtectionZone, "Protection Zone");
  ImGui::SameLine();
  drawFlagToggle("nopvp", ICON_FA_HAND, Domain::TileFlag::NoPvp, "No PvP");
  ImGui::SameLine();
  drawFlagToggle("nologout", ICON_FA_DOOR_CLOSED, Domain::TileFlag::NoLogout, "No Logout");
  ImGui::SameLine();
  drawFlagToggle("pvp", ICON_FA_SKULL, Domain::TileFlag::PvpZone, "PvP Zone");

  if (current_tile_->isHouseTile()) {
    ImGui::Text("House: %u", current_tile_->getHouseId());
  } else {
    ImGui::TextDisabled("House: none");
  }
}

void BrowseTileWindow::ensureRenderersInitialized() {
  // Initialize or update ItemsListRenderer
  if (!items_list_renderer_) {
    items_list_renderer_ = std::make_unique<BrowseTile::ItemsListRenderer>(
        map_, sprite_manager_, session_);
  } else {
    items_list_renderer_->setContext(map_, sprite_manager_, session_);
  }
  items_list_renderer_->setTechnicalItemContext(client_data_, technical_items_);

  // Initialize or update SpawnCreatureRenderer
  if (!spawn_creature_renderer_) {
    spawn_creature_renderer_ =
        std::make_unique<BrowseTile::SpawnCreatureRenderer>(sprite_manager_,
                                                            client_data_);
  } else {
    spawn_creature_renderer_->setContext(sprite_manager_, client_data_);
  }
}

} // namespace MapEditor::UI
