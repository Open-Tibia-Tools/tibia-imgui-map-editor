#include "UI/Windows/BrowseTile/ItemsListRenderer.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyPlanner.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI::BrowseTile {

namespace {

namespace SC = SemanticColors;
constexpr float kRowHeight = 32.0f;
constexpr float kIconBoxSize = 28.0f;
constexpr const char *kDragPayloadType = "BROWSE_TILE_ITEM_V2";

struct DragItemPayload {
  uint64_t instance_id = 0;
  size_t stack_index = 0;
  bool is_ground = false;
};

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const ItemsListContext &ctx) noexcept {
  if (const auto *type = item.getType()) {
    return type;
  }
  return ctx.client_data
             ? ctx.client_data->getItemTypeByServerId(item.getServerId())
             : nullptr;
}

[[nodiscard]] uint16_t safeServerId(const Domain::Item &item) noexcept {
  const uint32_t sid = item.getServerId();
  return (sid > 0u && sid <= 0xFFFFu) ? static_cast<uint16_t>(sid) : uint16_t{0};
}

[[nodiscard]] ItemListAction makeRowAction(ItemListActionKind kind,
                                           const Domain::Item &item,
                                           size_t stack_index,
                                           bool is_ground) noexcept {
  return {.kind = kind,
          .instance_id = item.getInstanceId(),
          .stack_index = stack_index,
          .is_ground = is_ground,
          .server_id = safeServerId(item)};
}

void drawRowIcon(ImDrawList *dl, const Domain::Item &item,
                 const Domain::ItemType *type, ImVec2 icon_min,
                 const ItemsListContext &ctx) {
  const ImVec2 icon_max(icon_min.x + kIconBoxSize, icon_min.y + kIconBoxSize);
  dl->AddRectFilled(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_FrameBg),
                    2.0f);
  dl->AddRect(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);

  const ImVec2 inner_min(icon_min.x + 1.0f, icon_min.y + 1.0f);
  const ImVec2 inner_max(icon_max.x - 1.0f, icon_max.y - 1.0f);
  const auto indicator =
      Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, indicator, inner_min, inner_max);
    return;
  }

  if (ctx.sprite_manager && type) {
    const bool uses_sub =
        type->isFluidContainer() || type->isSplash() || type->isStackable();
    const std::optional<uint16_t> sub =
        uses_sub ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
    if (const auto *tex =
            Utils::GetItemPreview(*ctx.sprite_manager, type, sub, 0);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          inner_min, inner_max,
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
                   ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
                   ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
      return;
    }
  }

  const ImVec2 gsz = ImGui::CalcTextSize(ICON_FA_CUBE);
  dl->AddText(ImVec2(std::floor(icon_min.x + (kIconBoxSize - gsz.x) * 0.5f),
                     std::floor(icon_min.y + (kIconBoxSize - gsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(SC::MutedText()), ICON_FA_CUBE);
}

[[nodiscard]] std::string formatRowLabel(const Domain::Item &item,
                                         const Domain::ItemType *type,
                                         bool is_ground) {
  std::string label =
      (type && !type->name.empty())
          ? std::format("{} ({})", type->name, item.getServerId())
          : std::format("Item {}", item.getServerId());
  if (is_ground) {
    label += " [GND]";
  } else if (type && type->isStackable() && item.getCount() > 1u) {
    label += std::format(" x{}", item.getCount());
  }
  return label;
}

} // namespace

ItemListActionKind
ItemsListRenderer::renderToolbar(const ToolbarFlags &flags) const {
  ItemListActionKind action = ItemListActionKind::None;
  const float sp = ImGui::GetStyle().ItemSpacing.x;

  ImGui::Spacing();
  if (Utils::RenderSquareIconButton(
          "BTProps", ICON_FA_SLIDERS,
          flags.can_open_properties
              ? "Open floating Properties window (Double-click)"
              : "Select an entity to open Properties",
          false, !flags.can_open_properties, SC::INFO)) {
    action = ItemListActionKind::OpenProperties;
  }

  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton(
          "BTMoveUp", ICON_FA_ARROW_UP,
          flags.can_move_up ? "Move item up in stack"
                            : "Cannot move item higher in stack",
          false, !flags.can_move_up, SC::INFO)) {
    action = ItemListActionKind::MoveUp;
  }

  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton(
          "BTMoveDown", ICON_FA_ARROW_DOWN,
          flags.can_move_down ? "Move item down in stack"
                              : "Cannot move item lower in stack",
          false, !flags.can_move_down, SC::INFO)) {
    action = ItemListActionKind::MoveDown;
  }

  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton(
          "BTRotate", ICON_FA_ROTATE_RIGHT,
          flags.can_rotate ? "Rotate selected item"
                           : "Selected item cannot be rotated",
          false, !flags.can_rotate, SC::INFO)) {
    action = ItemListActionKind::RotateItem;
  }

  ImGui::SameLine(0.0f, sp);
  const char *door_icon =
      flags.door_is_open ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN;
  const char *door_tip =
      flags.can_switch_door
          ? (flags.door_is_open ? "Close door" : "Open door")
          : "Switch door (select a switchable door)";
  if (Utils::RenderSquareIconButton("BTSwitchDoor", door_icon, door_tip, false,
                                    !flags.can_switch_door, SC::INFO)) {
    action = ItemListActionKind::SwitchDoor;
  }

  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton(
          "BTSelectRaw", ICON_FA_EYE_DROPPER,
          flags.can_select_raw ? "Select RAW brush for selected item"
                               : "Select a valid item to pick RAW brush",
          false, !flags.can_select_raw, SC::INFO)) {
    action = ItemListActionKind::SelectRaw;
  }

  ImGui::SameLine(0.0f, sp);
  const char *del_tip =
      !flags.can_delete          ? "Select an entity to delete"
      : flags.spawn_selected     ? "Delete spawn from tile (Del)"
      : flags.creature_selected  ? "Delete creature from tile (Del)"
                                 : "Delete item from tile (Del)";
  if (Utils::RenderSquareIconButton("BTDelete", ICON_FA_TRASH, del_tip, false,
                                    !flags.can_delete, SC::DANGER)) {
    action = ItemListActionKind::DeleteSelected;
  }

  ImGui::Spacing();
  ImGui::Separator();
  return action;
}

void ItemsListRenderer::rebuildRows(const Domain::Tile *tile) {
  rows_.clear();
  if (!tile) {
    return;
  }
  if (const Domain::Item *ground = tile->getGround()) {
    rows_.push_back({ground, ground->getInstanceId(), 0u, true});
  }
  const auto &items = tile->getItems();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i]) {
      rows_.push_back({items[i].get(), items[i]->getInstanceId(), i, false});
    }
  }
}

ItemListAction ItemsListRenderer::renderList(const ItemsListContext &ctx) {
  ItemListAction action{};
  rebuildRows(ctx.tile);
  if (rows_.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "No items on this tile.");
    return action;
  }

  const size_t stacked_count = ctx.tile ? ctx.tile->getItemCount() : 0u;
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(rows_.size()), kRowHeight);
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      renderItemRow(rows_[static_cast<size_t>(i)], stacked_count, ctx, action);
    }
  }
  return action;
}

void ItemsListRenderer::renderItemRow(const RowEntry &row, size_t stacked_count,
                                      const ItemsListContext &ctx,
                                      ItemListAction &out_action) {
  if (!row.item) {
    return;
  }
  const Domain::Item &item = *row.item;
  const Domain::ItemType *type = resolveItemType(item, ctx);
  const bool is_selected =
      (row.instance_id != 0u &&
       row.instance_id == ctx.selected_item_instance_id);

  // Key ImGui IDs strictly by ABA instance_id (never raw pointers).
  ImGui::PushID(static_cast<int>(row.instance_id & 0x7FFFFFFFu));
  ImGui::PushID(static_cast<int>((row.instance_id >> 31u) & 0x7FFFFFFFu));

  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(80.0f, ImGui::GetContentRegionAvail().x);
  const std::string label = formatRowLabel(item, type, row.is_ground);

  if (ImGui::Selectable("##ItemRowSel", is_selected,
                        ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(avail_w, kRowHeight))) {
    out_action = makeRowAction(ItemListActionKind::SelectItem, item,
                               row.stack_index, row.is_ground);
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        ctx.can_open_properties) {
      out_action = makeRowAction(ItemListActionKind::OpenProperties, item,
                                 row.stack_index, row.is_ground);
    }
  }

  if (ImGui::IsItemHovered() &&
      ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    out_action = makeRowAction(ItemListActionKind::SelectItem, item,
                               row.stack_index, row.is_ground);
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kRowHeight);
  dl->PushClipRect(row_min, row_max, true);

  const float icon_y =
      std::floor(row_min.y + (kRowHeight - kIconBoxSize) * 0.5f);
  drawRowIcon(dl, item, type, ImVec2(row_min.x + 2.0f, icon_y), ctx);

  const float text_x = row_min.x + 2.0f + kIconBoxSize + 6.0f;
  const float text_y =
      std::floor(row_min.y + (kRowHeight - ImGui::GetTextLineHeight()) * 0.5f);
  dl->AddText(ImVec2(text_x, text_y),
              ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()), label.c_str());
  dl->PopClipRect();

  // Drag source for stack reorder / drag-out deletion
  if (ctx.has_session && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
    const DragItemPayload payload{
        .instance_id = row.instance_id,
        .stack_index = row.stack_index,
        .is_ground = row.is_ground,
    };
    ImGui::SetDragDropPayload(kDragPayloadType, &payload, sizeof(payload));
    ImGui::TextUnformatted(label.c_str());
    ImGui::EndDragDropSource();
  }

  // Drop target for reordering stacked (non-ground) items
  if (ctx.has_session && !row.is_ground && ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *payload =
            ImGui::AcceptDragDropPayload(kDragPayloadType)) {
      if (payload->DataSize == sizeof(DragItemPayload)) {
        const auto *src = static_cast<const DragItemPayload *>(payload->Data);
        if (!src->is_ground && src->stack_index != row.stack_index) {
          out_action = ItemListAction{
              .kind = ItemListActionKind::SwapItems,
              .instance_id = src->instance_id,
              .stack_index = src->stack_index,
              .target_stack_index = row.stack_index,
              .is_ground = false,
          };
        }
      }
    }
    ImGui::EndDragDropTarget();
  }

  // Right-click item context menu
  if (ImGui::BeginPopupContextItem("##ItemRowCtx")) {
    const bool can_up = ctx.has_session && !row.is_ground && row.stack_index > 0u;
    const bool can_down = ctx.has_session && !row.is_ground &&
                          (row.stack_index + 1u < stacked_count);
    const bool can_raw = ctx.can_select_raw && !item.isInvalidOtbmItem() &&
                         safeServerId(item) > 0u;
    const Services::Properties::PropertyTarget row_target{
        .kind = Services::Properties::PropertyTargetKind::Item,
        .pos = ctx.tile_pos,
        .instance_id = row.instance_id,
    };
    const auto *store =
        ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;
    const bool can_rot =
        ctx.has_session && ctx.map &&
        Services::Properties::PropertyPlanner::planItemRotate(*ctx.map,
                                                              row_target, store)
            .has_changes;
    const bool can_door =
        ctx.has_session && ctx.map &&
        Services::Properties::PropertyPlanner::planDoorSwitch(
            *ctx.map, row_target, ctx.brushes, ctx.client_data)
            .has_changes;

    auto emit = [&](ItemListActionKind kind) {
      out_action = makeRowAction(kind, item, row.stack_index, row.is_ground);
    };

    if (ImGui::MenuItem(ICON_FA_SLIDERS " Properties...", nullptr, false,
                        ctx.can_open_properties)) {
      emit(ItemListActionKind::OpenProperties);
    }
    if (ImGui::MenuItem(ICON_FA_EYE_DROPPER " Select RAW", nullptr, false,
                        can_raw)) {
      emit(ItemListActionKind::SelectRaw);
    }
    if (ImGui::MenuItem(ICON_FA_DOOR_OPEN " Switch Door", nullptr, false,
                        can_door)) {
      emit(ItemListActionKind::SwitchDoor);
    }
    if (ImGui::MenuItem(ICON_FA_ROTATE_RIGHT " Rotate Item", nullptr, false,
                        can_rot)) {
      emit(ItemListActionKind::RotateItem);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FA_ARROW_UP " Move Up", nullptr, false, can_up)) {
      emit(ItemListActionKind::MoveUp);
    }
    if (ImGui::MenuItem(ICON_FA_ARROW_DOWN " Move Down", nullptr, false,
                        can_down)) {
      emit(ItemListActionKind::MoveDown);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FA_TRASH " Delete", "Del", false,
                        ctx.has_session)) {
      emit(ItemListActionKind::DeleteItem);
    }
    ImGui::EndPopup();
  }

  ImGui::PopID();
  ImGui::PopID();
}

ItemListAction ItemsListRenderer::checkDragOutDeletion(
    const Domain::Tile *current_tile) const {
  ItemListAction action{};
  if (!current_tile || !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    return action;
  }
  const ImGuiPayload *payload = ImGui::GetDragDropPayload();
  if (!payload || !payload->IsDataType(kDragPayloadType) ||
      payload->DataSize != sizeof(DragItemPayload)) {
    return action;
  }

  const ImVec2 mouse_pos = ImGui::GetMousePos();
  const ImVec2 win_pos = ImGui::GetWindowPos();
  const ImVec2 win_size = ImGui::GetWindowSize();
  const bool outside =
      (mouse_pos.x < win_pos.x || mouse_pos.x > win_pos.x + win_size.x ||
       mouse_pos.y < win_pos.y || mouse_pos.y > win_pos.y + win_size.y);
  if (!outside) {
    return action;
  }

  const auto *src = static_cast<const DragItemPayload *>(payload->Data);
  action.kind = ItemListActionKind::DeleteItem;
  action.instance_id = src->instance_id;
  action.stack_index = src->stack_index;
  action.is_ground = src->is_ground;
  return action;
}

} // namespace MapEditor::UI::BrowseTile
