#include "ItemsListRenderer.h"
#include "Application/EditorSession.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>

namespace MapEditor::UI::BrowseTile {

ItemsListRenderer::ItemsListRenderer(Domain::ChunkedMap *map,
                                     Services::SpriteManager *spriteManager,
                                     AppLogic::EditorSession *session)
    : map_(map), sprite_manager_(spriteManager), session_(session) {}

void ItemsListRenderer::setContext(Domain::ChunkedMap *map,
                                   Services::SpriteManager *spriteManager,
                                   AppLogic::EditorSession *session) {
  map_ = map;
  sprite_manager_ = spriteManager;
  session_ = session;
}

void ItemsListRenderer::setTechnicalItemContext(
    const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *techItems) {
  client_data_ = clientData;
  technical_items_ = techItems;
}

void ItemsListRenderer::render(const Domain::Tile *current_tile,
                               const Domain::Position &current_pos,
                               int &selected_index, bool &spawn_selected,
                               bool &creature_selected) {
  if (!current_tile)
    return;

  // Calculate total items to display
  int ground_count = current_tile->hasGround() ? 1 : 0;
  size_t item_count = current_tile->getItemCount();
  int total_items = ground_count + static_cast<int>(item_count);

  // Use ImGuiListClipper for performance with large item stacks (e.g. trash
  // tiles)
  ImGuiListClipper clipper;
  // Hoist items vector access outside the loop for performance
  const auto &items = current_tile->getItems();
  clipper.Begin(total_items);

  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      if (ground_count > 0 && i == 0) {
        // Render Ground (always index 0 if present)
        const Domain::Item *ground = current_tile->getGround();
        renderItemRow(ground, ground->getType(), i, true, current_pos,
                      selected_index, spawn_selected, creature_selected);
      } else {
        // Render Stacked Items
        // Map display index 'i' to item vector index
        int item_idx = i - ground_count;

        if (item_idx >= 0 && static_cast<size_t>(item_idx) < items.size()) {
          const Domain::Item *item = items[item_idx].get();
          renderItemRow(item, item->getType(), i, false, current_pos,
                        selected_index, spawn_selected, creature_selected);
        }
      }
    }
  }
}

void ItemsListRenderer::renderItemRow(const Domain::Item *item,
                                      const Domain::ItemType *type,
                                      int display_index, bool is_ground,
                                      const Domain::Position &current_pos,
                                      int &selected_index, bool &spawn_selected,
                                      bool &creature_selected) {
  ImGui::PushID(item);

  bool image_rendered = false;
  const auto indicator =
      Utils::resolveItemIndicator(type, client_data_, technical_items_);
  if (indicator != Core::TileIndicatorType::None) {
    const ImVec2 slotMin = ImGui::GetCursorScreenPos();
    const ImVec2 slotMax(slotMin.x + 32.0f, slotMin.y + 32.0f);
    ImGui::Dummy(ImVec2(32, 32));
    drawTileIndicator(ImGui::GetWindowDrawList(), indicator, slotMin, slotMax);
    image_rendered = true;
  } else if (sprite_manager_ && type) {
    if (auto *texture = Utils::GetItemPreview(*sprite_manager_, type)) {
      bool is_sel = (selected_index == display_index);
      Utils::RenderPreviewCard(texture, 32.0f, is_sel);
      image_rendered = true;
    }
  }

  // Ensure consistent row height for clipper by adding placeholder if no image
  if (!image_rendered) {
    ImGui::Dummy(ImVec2(32, 32));
  }

  ImGui::SameLine();

  std::string label =
      type && !type->name.empty()
          ? std::format("{} ({})", type->name, item->getServerId())
          : std::format("Item {}", item->getServerId());

  if (is_ground) {
    label += " [GND]";
  } else if (item->getCount() > 1) {
    label += std::format(" x{}", item->getCount());
  }

  bool is_selected = (selected_index == display_index);
  if (ImGui::Selectable(label.c_str(), is_selected)) {
    selected_index = display_index;
    spawn_selected = false;
    creature_selected = false;
  }

  // Drag source
  if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
    ImGui::SetDragDropPayload("BROWSE_TILE_ITEM", &display_index, sizeof(int));
    ImGui::Text("%s", label.c_str());
    ImGui::EndDragDropSource();
  }

  // Drop target
  if (ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *payload =
            ImGui::AcceptDragDropPayload("BROWSE_TILE_ITEM")) {
      int source_index = *(const int *)payload->Data;
      if (source_index != display_index) {
        handleItemDragDrop(source_index, display_index, current_pos,
                           selected_index);
      }
    }
    ImGui::EndDragDropTarget();
  }

  ImGui::PopID();
}

ToolbarAction ItemsListRenderer::renderToolbar(
    const Domain::Tile *current_tile, const Domain::Position &current_pos,
    int &selected_index, bool spawn_selected, bool creature_selected,
    ToolbarFlags flags) {
  ToolbarAction action = ToolbarAction::None;

  if (!current_tile)
    return action;

  bool has_selection = selected_index >= 0;
  bool can_execute = has_selection && session_ && map_;
  const float btn_h = ImGui::GetFrameHeight();
  const ImVec2 sq_btn(btn_h, btn_h);

  // Add spacing before buttons
  ImGui::Spacing();

  // Move up button
  ImGui::BeginDisabled(!can_execute ||
                       selected_index <= (current_tile->hasGround() ? 1 : 0));
  if (ImGui::Button(ICON_FA_ARROW_UP, sq_btn)) {
    bool has_ground = current_tile->hasGround();
    int src_idx = has_ground ? selected_index - 1 : selected_index;
    int dst_idx = has_ground ? selected_index - 2 : selected_index - 1;

    if (src_idx >= 0 && dst_idx >= 0) {
      moveItem(current_pos, src_idx, dst_idx, selected_index);
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Move item up in stack");
  }
  ImGui::EndDisabled();

  ImGui::SameLine();

  // Move down button
  size_t max_index = current_tile->getItemCount();
  if (current_tile->hasGround())
    max_index++;

  ImGui::BeginDisabled(!can_execute ||
                       selected_index >= static_cast<int>(max_index) - 1);
  if (ImGui::Button(ICON_FA_ARROW_DOWN, sq_btn)) {
    bool has_ground = current_tile->hasGround();
    int src_idx = has_ground ? selected_index - 1 : selected_index;
    int dst_idx = has_ground ? selected_index : selected_index + 1;

    if (src_idx >= 0 && dst_idx >= 0) {
      moveItem(current_pos, src_idx, dst_idx, selected_index);
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Move item down in stack");
  }
  ImGui::EndDisabled();

  ImGui::SameLine();

  // Delete button
  bool can_delete_item = has_selection && session_ && map_;
  bool can_delete_spawn =
      spawn_selected && session_ && map_ && current_tile->hasSpawn();
  bool can_delete_creature =
      creature_selected && session_ && map_ && current_tile->hasCreature();
  bool can_delete = can_delete_item || can_delete_spawn || can_delete_creature;

  ImGui::BeginDisabled(!can_delete);
  if (ImGui::Button(ICON_FA_TRASH, sq_btn)) {
    if (can_delete_spawn) {
      // Delegate spawn deletion to parent
      action = ToolbarAction::DeleteSpawn;
    } else if (can_delete_creature) {
      // Delegate creature deletion to parent
      action = ToolbarAction::DeleteCreature;
    } else if (can_delete_item) {
      // Handle item deletion internally
      handleDelete(selected_index, current_tile, current_pos, selected_index);
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    if (spawn_selected) {
      ImGui::SetTooltip("Delete spawn from tile");
    } else if (creature_selected) {
      ImGui::SetTooltip("Delete creature from tile");
    } else {
      ImGui::SetTooltip("Delete item from tile");
    }
  }
  ImGui::EndDisabled();

  ImGui::SameLine();
  ImGui::BeginDisabled(!flags.can_select_raw || !has_selection);
  if (ImGui::Button(ICON_FA_EYE_DROPPER, sq_btn)) {
    action = ToolbarAction::SelectRaw;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Select RAW brush for selected item");
  }
  ImGui::EndDisabled();

  ImGui::SameLine();
  ImGui::BeginDisabled(!flags.can_switch_door || !has_selection);
  if (ImGui::Button(flags.door_is_open ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN,
                    sq_btn)) {
    action = ToolbarAction::SwitchDoor;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(flags.can_switch_door
                          ? (flags.door_is_open ? "Close door" : "Open door")
                          : "Switch door (select a brush door)");
  }
  ImGui::EndDisabled();

  ImGui::Spacing();
  ImGui::Separator();

  return action;
}

void ItemsListRenderer::handleItemDragDrop(int source_index, int display_index,
                                           const Domain::Position &current_pos,
                                           int &selected_index) {
  if (session_ && map_) {
    // Need to re-fetch context to map indices (requires hasGround check)
    const Domain::Tile *tile = map_->getTile(current_pos);
    if (tile) {
      bool has_ground = tile->hasGround();
      int src_item_idx = has_ground ? source_index - 1 : source_index;
      int dst_item_idx = has_ground ? display_index - 1 : display_index;

      if (src_item_idx >= 0 && dst_item_idx >= 0) {
        swapItems(current_pos, src_item_idx, dst_item_idx);
      }
      selected_index = display_index;
    }
  }
}

void ItemsListRenderer::checkDragOutDeletion(
    const Domain::Tile *current_tile, const Domain::Position &current_pos,
    int &selected_index) {
  // This is called from the parent context (Browse Tile window), so
  // GetWindowPos returns parent bounds.
  if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
      ImGui::GetDragDropPayload() != nullptr) {
    const ImGuiPayload *payload = ImGui::GetDragDropPayload();
    if (payload->IsDataType("BROWSE_TILE_ITEM")) {
      ImVec2 mouse_pos = ImGui::GetMousePos();
      ImVec2 window_pos = ImGui::GetWindowPos();
      ImVec2 window_size = ImGui::GetWindowSize();

      bool outside = (mouse_pos.x < window_pos.x ||
                      mouse_pos.x > window_pos.x + window_size.x ||
                      mouse_pos.y < window_pos.y ||
                      mouse_pos.y > window_pos.y + window_size.y);

      if (outside) {
        int source_index = *(const int *)payload->Data;
        handleDelete(source_index, current_tile, current_pos, selected_index);
      }
    }
  }
}

void ItemsListRenderer::handleDelete(int source_index,
                                     const Domain::Tile *current_tile,
                                     const Domain::Position &current_pos,
                                     int &selected_index) {
  if (!session_ || !map_ || !current_tile || source_index < 0)
    return;

  const bool has_ground = current_tile->hasGround();
  const bool is_ground = has_ground && source_index == 0;
  const int item_idx_signed = has_ground ? source_index - 1 : source_index;
  if (!is_ground &&
      (item_idx_signed < 0 ||
       static_cast<size_t>(item_idx_signed) >= current_tile->getItemCount())) {
    return;
  }

  auto &hm = session_->getHistoryManager();
  auto &selection = session_->getSelectionService();
  hm.beginOperation("Delete item", Domain::History::ActionType::Other, &selection);
  hm.recordTileBefore(current_pos, current_tile);

  // Get mutable tile for operation
  Domain::Tile *mutable_tile = map_->getTile(current_pos);
  if (mutable_tile) {
    if (is_ground) {
      mutable_tile->setGround(nullptr);
      selection.removeEntity(Domain::Selection::EntityId{
          current_pos, Domain::Selection::EntityType::Ground, 0});
    } else {
      const size_t item_idx = static_cast<size_t>(item_idx_signed);
      if (item_idx < mutable_tile->getItemCount()) {
        mutable_tile->removeItem(item_idx);
        selection.onTileItemRemoved(current_pos,
                                    static_cast<uint32_t>(item_idx));
      }
    }
    mutable_tile->markDirty();
    map_->markChanged();
  }
  hm.endOperation(map_, &selection);
  const Domain::Position pos_list[1] = {current_pos};
  session_->notifyTilesMutated(pos_list);
  selected_index = -1;
}

void ItemsListRenderer::swapItems(const Domain::Position &pos, int src_idx,
                                  int dst_idx) {
  if (!session_ || !map_ || src_idx < 0 || dst_idx < 0)
    return;
  auto &hm = session_->getHistoryManager();
  auto &selection = session_->getSelectionService();
  Domain::Tile *mutable_tile = map_->getTile(pos);
  if (!mutable_tile)
    return;

  const size_t src = static_cast<size_t>(src_idx);
  const size_t dst = static_cast<size_t>(dst_idx);
  if (src >= mutable_tile->getItemCount() ||
      dst >= mutable_tile->getItemCount())
    return;

  hm.beginOperation("Reorder item", Domain::History::ActionType::Other, &selection);
  hm.recordTileBefore(pos, mutable_tile);
  mutable_tile->swapItems(src, dst);
  selection.onTileItemSwapped(pos, static_cast<uint32_t>(src),
                              static_cast<uint32_t>(dst));
  mutable_tile->markDirty();
  map_->markChanged();
  hm.endOperation(map_, &selection);
  const Domain::Position pos_list[1] = {pos};
  session_->notifyTilesMutated(pos_list);
}

void ItemsListRenderer::moveItem(const Domain::Position &pos, int src_idx,
                                 int dst_idx, int &selected_index) {
  swapItems(pos, src_idx, dst_idx);
  // Follow the moved item
  if (src_idx < dst_idx)
    selected_index++;
  else
    selected_index--;
}

} // namespace MapEditor::UI::BrowseTile
