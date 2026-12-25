#include "MapContextMenu.h"

#include "Brushes/Core/IBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/INotificationSink.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <ranges>
#include <string_view>

#include "MapContextMenuHelpers.h"

namespace MapEditor::UI {

void MapContextMenu::renderItemActions(
    Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) {
  if (!has_single_selection_context_ || !current_tile_) {
    return;
  }

  const auto *active_item = getActiveItem(
      current_tile_, getTopSelectedItem(history, current_tile_, position_));
  const auto *selected_item = selected_item_ ? selected_item_ : active_item;
  Domain::Item *mutable_selected_item =
      getMutableActiveItem(document, position_, selected_item);
  const auto *client_data = document ? document->getClientData() : nullptr;
  const auto *selected_type = selected_item ? (selected_item->getType() ? selected_item->getType() : (client_data ? client_data->getItemTypeByServerId(selected_item->getServerId()) : nullptr)) : nullptr;
  const bool can_rotate =
      selected_item &&
      ((can_rotate_item_callback_ &&
        can_rotate_item_callback_(position_, selected_item)) ||
       (selected_type && selected_type->rotateTo != 0));
  const auto door_state =
      door_state_callback_ ? door_state_callback_(position_, selected_item)
                           : std::nullopt;
  const bool can_switch_door =
      selected_item &&
      (can_switch_door_callback_ &&
       can_switch_door_callback_(position_, selected_item));
  const bool has_name = selected_type && !selected_type->name.empty();
  const auto *destination =
      selected_item ? selected_item->getTeleportDestination() : nullptr;
  const bool has_spawn = current_tile_->hasSpawn();
  const bool has_creature = current_tile_->hasCreature();

  if (!selected_item && !has_spawn && !has_creature) {
    return;
  }

  if (selected_item &&
      ImGui::MenuItem(ICON_FA_TAG " Copy Server ID")) {
    copyTextToClipboard(std::to_string(selected_item->getServerId()),
                        "Item ID copied to clipboard!", notification_sink_);
  }

  if (selected_item &&
      ImGui::MenuItem(ICON_FA_ID_CARD " Copy Item Client ID")) {
    copyTextToClipboard(std::to_string(selected_item->getClientId()),
                        "Item client ID copied to clipboard!",
                        notification_sink_);
  }

  if (selected_item && has_name &&
      ImGui::MenuItem(ICON_FA_FILE_LINES " Copy Item Name")) {
    copyTextToClipboard(selected_type->name, "Item name copied to clipboard!",
                        notification_sink_);
  }

  if (can_rotate && ImGui::MenuItem(ICON_FA_ROTATE_RIGHT " Rotate Item")) {
    const bool rotated =
        rotate_item_callback_ && rotate_item_callback_(position_, selected_item);
    if (!rotated && mutable_selected_item && selected_type &&
        selected_type->rotateTo != 0) {
      mutable_selected_item->setServerId(selected_type->rotateTo);
      if (document && document->getMap()) {
        if (auto *tile = document->getMap()->getTile(position_)) {
          tile->markDirty();
        }
      }
      if (document) {
        document->setModified(true);
      }
    }
  }

  if (has_creature && rotate_creature_callback_ &&
      ImGui::MenuItem(ICON_FA_ROTATE_RIGHT " Rotate Creature")) {
    rotate_creature_callback_(position_);
  }

  const char *doorActionLabel = ICON_FA_DOOR_OPEN " Switch Door";
  if (door_state.has_value()) {
    doorActionLabel = *door_state ? ICON_FA_DOOR_CLOSED " Close Door"
                                  : ICON_FA_DOOR_OPEN " Open Door";
  }

  if (ImGui::MenuItem(doorActionLabel, nullptr, false, can_switch_door)) {
    if (!switch_door_callback_ ||
        !switch_door_callback_(position_, selected_item)) {
      Core::notifyWarning(notification_sink_, "Item is not a door", 2500);
    }
  }

  if (destination &&
      ImGui::MenuItem(ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE " Go To Destination")) {
    if (goto_callback_) {
      goto_callback_(*destination);
    }
  }
}

void MapContextMenu::renderNavigationActions() {
  // Integrated into renderItemActions to preserve wx menu order.
}

namespace {

void showSelectedBrushToast(Core::INotificationSink *notification_sink,
                            std::string_view selected_brush) {
  if (selected_brush.empty()) {
    Core::notifyWarning(notification_sink,
                        "No matching brush found for this tile", 2500);
    return;
  }
  Core::notifySuccess(notification_sink,
                      std::format("Selected brush: {}", selected_brush), 2000);
}

} // namespace

void MapContextMenu::renderGroundBrushSubmenu(
    const char *label, const Core::IMapDocumentView *document) {
  if (!ImGui::BeginMenu(label)) {
    return;
  }

  const ImGuiStyle &style = ImGui::GetStyle();
  const float textH = ImGui::GetTextLineHeight();
  const float iconSize = std::max(16.0f, std::floor(textH));
  const float spacing = style.ItemInnerSpacing.x;
  const float padX = std::max(2.0f, std::floor(style.FramePadding.x * 0.5f));
  const float padY = std::max(2.0f, std::floor(style.FramePadding.y * 0.5f));
  const float rowHeight = std::max(iconSize, textH) + padY * 2.0f;
  const float trailingPad =
      std::max(style.FramePadding.x * 2.0f, spacing * 2.0f);

  float maxRowWidth = std::max(140.0f, textH * 10.0f);
  for (const auto &cand : ground_candidates_) {
    const float w =
        padX + iconSize + spacing +
        ImGui::CalcTextSize(cand.name.c_str(),
                            cand.name.c_str() + cand.name.size())
            .x +
        trailingPad;
    maxRowWidth = std::max(maxRowWidth, w);
  }

  auto *client_data = document ? document->getClientData() : nullptr;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  for (size_t idx = 0; idx < ground_candidates_.size(); ++idx) {
    const auto &cand = ground_candidates_[idx];
    ImGui::PushID(static_cast<int>(idx));
    const bool clicked = ImGui::Selectable("##ground_brush_candidate", false,
                                           ImGuiSelectableFlags_None,
                                           ImVec2(maxRowWidth, rowHeight));
    const ImVec2 itemMin = ImGui::GetItemRectMin();
    const ImVec2 itemMax = ImGui::GetItemRectMax();
    const float iconX = std::floor(itemMin.x + padX);
    const float iconY =
        std::floor(itemMin.y + (rowHeight - iconSize) * 0.5f);
    const ImVec2 iconMin(iconX, iconY);
    const ImVec2 iconMax(iconX + iconSize, iconY + iconSize);

    const auto preview = Utils::ResolveBrushPreview(
        cand.brush, client_data, sprite_manager_, false, 0);
    if (preview.texture && preview.texture->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          iconMin, iconMax,
          static_cast<float>(std::max<uint32_t>(1u, preview.texture->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, preview.texture->getHeight())));
      dl->AddImage(
          static_cast<ImTextureID>(
              static_cast<uintptr_t>(preview.texture->id())),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
    } else {
      const ImVec2 glyphSize = ImGui::CalcTextSize(ICON_FA_LAYER_GROUP);
      dl->AddText(
          ImVec2(std::floor(iconX + (iconSize - glyphSize.x) * 0.5f),
                 std::floor(itemMin.y + (rowHeight - glyphSize.y) * 0.5f)),
          ImGui::GetColorU32(ImGuiCol_TextDisabled), ICON_FA_LAYER_GROUP);
    }

    const float textX = std::floor(iconX + iconSize + spacing);
    const float textY = std::floor(itemMin.y + (rowHeight - textH) * 0.5f);
    const ImVec2 clipMin(textX, itemMin.y);
    const ImVec2 clipMax(std::max(textX, itemMax.x - padX), itemMax.y);
    dl->PushClipRect(clipMin, clipMax, true);
    dl->AddText(ImVec2(textX, textY), ImGui::GetColorU32(ImGuiCol_Text),
                cand.name.c_str(), cand.name.c_str() + cand.name.size());
    dl->PopClipRect();

    if (clicked && cand.brush && select_specific_brush_callback_) {
      showSelectedBrushToast(notification_sink_,
                             select_specific_brush_callback_(cand.brush));
    }
    ImGui::PopID();
  }
  ImGui::EndMenu();
}

void MapContextMenu::renderBrushSelectionActions(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) {
  const bool callbacks_ready = static_cast<bool>(select_brush_callback_) &&
                               static_cast<bool>(can_select_brush_callback_);
  if (!callbacks_ready || !current_tile_ || !has_single_selection_context_) {
    return;
  }

  struct BrushOption {
    const char *label;
    BrushPickMode mode;
  };

  constexpr std::array brush_options{
      BrushOption{ICON_FA_DRAGON " Select Creature", BrushPickMode::Creature},
      BrushOption{ICON_FA_FIRE " Select Spawn", BrushPickMode::Spawn},
      BrushOption{ICON_FA_CUBE " Select RAW", BrushPickMode::Raw},
      BrushOption{ICON_FA_DUNGEON " Select Wallbrush", BrushPickMode::Wall},
      BrushOption{ICON_FA_PAINT_ROLLER " Select Wall Decoration", BrushPickMode::WallDecoration},
      BrushOption{ICON_FA_RUG " Select Carpetbrush", BrushPickMode::Carpet},
      BrushOption{ICON_FA_BORDER_ALL " Select Borderbrush", BrushPickMode::Border},
      BrushOption{ICON_FA_TABLE " Select Tablebrush", BrushPickMode::Table},
      BrushOption{ICON_FA_TREE " Select Doodadbrush", BrushPickMode::Doodad},
      BrushOption{ICON_FA_DOOR_CLOSED " Select Doorbrush", BrushPickMode::Door},
      BrushOption{ICON_FA_LAYER_GROUP " Select Groundbrush", BrushPickMode::Ground},
      BrushOption{ICON_FA_BOXES_STACKED " Select Collection", BrushPickMode::Collection},
      BrushOption{ICON_FA_HOUSE " Select House", BrushPickMode::House},
      BrushOption{ICON_FA_RIGHT_FROM_BRACKET " Select House Exit", BrushPickMode::HouseExit},
  };

  const auto brush_context =
      buildBrushMenuContext(document, history, current_tile_, position_);

  const bool use_ground_candidates =
      static_cast<bool>(get_ground_brush_candidates_callback_) &&
      static_cast<bool>(select_specific_brush_callback_);
  if (use_ground_candidates) {
    const uint32_t map_rev =
        (document && document->getMap()) ? document->getMap()->getRevision() : 0u;
    if (!ground_candidates_valid_ || ground_candidates_pos_ != position_ ||
        ground_candidates_tile_ != current_tile_ ||
        ground_candidates_item_ != brush_context.active_item ||
        ground_candidates_map_rev_ != map_rev) {
      ground_candidates_ = get_ground_brush_candidates_callback_(
          position_, brush_context.active_item);
      ground_candidates_pos_ = position_;
      ground_candidates_tile_ = current_tile_;
      ground_candidates_item_ = brush_context.active_item;
      ground_candidates_map_rev_ = map_rev;
      ground_candidates_valid_ = true;
    }
  }

  const auto can_select = [this, &brush_context,
                           use_ground_candidates](BrushPickMode mode) {
    if (mode == BrushPickMode::Ground && use_ground_candidates) {
      return !ground_candidates_.empty();
    }
    const auto *preferredItem = getPreferredBrushItem(mode, brush_context);
    return shouldOfferBrushOption(mode, brush_context) &&
           can_select_brush_callback_(position_, preferredItem, mode);
  };

  const auto try_select_brush = [this, &brush_context](BrushPickMode mode) {
    const auto *preferredItem = getPreferredBrushItem(mode, brush_context);
    showSelectedBrushToast(
        notification_sink_,
        select_brush_callback_(position_, preferredItem, mode));
  };

  const bool has_any = std::ranges::any_of(
      brush_options, [&can_select](const BrushOption &option) {
        return can_select(option.mode);
      });
  if (!has_any) {
    return;
  }

  for (const auto &option : brush_options) {
    if (!can_select(option.mode)) {
      continue;
    }
    if (option.mode == BrushPickMode::Ground && use_ground_candidates) {
      if (ground_candidates_.size() == 1) {
        if (ImGui::MenuItem(option.label)) {
          const auto &cand = ground_candidates_.front();
          if (cand.brush && select_specific_brush_callback_) {
            showSelectedBrushToast(notification_sink_,
                                   select_specific_brush_callback_(cand.brush));
          }
        }
      } else {
        renderGroundBrushSubmenu(option.label, document);
      }
      continue;
    }
    if (ImGui::MenuItem(option.label)) {
      try_select_brush(option.mode);
    }
  }
}

} // namespace MapEditor::UI
