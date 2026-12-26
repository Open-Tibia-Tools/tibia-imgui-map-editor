#include "UI/Widgets/Properties/TileStackView.h"

#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackContextMenu.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <optional>

namespace MapEditor::UI::Properties {

namespace {

namespace SC = SemanticColors;
namespace Visuals = TileStackVisuals;

struct TileStackDragPayload {
  uint64_t instance_id = 0u;
  size_t source_stack_index = 0u;
  Domain::Position source_tile_pos{};
};

[[nodiscard]] uint16_t safeServerId(const Domain::Item &item) noexcept {
  const uint32_t sid = item.getServerId();
  return (sid > 0u && sid <= 0xFFFFu) ? static_cast<uint16_t>(sid)
                                      : uint16_t{0};
}

[[nodiscard]] TileStackAction
makeRowAction(TileStackActionKind kind, const Domain::Item &item,
              size_t stack_index, bool is_ground) noexcept {
  return {.kind = kind,
          .item_instance_id = item.getInstanceId(),
          .stack_index = stack_index,
          .is_ground = is_ground,
          .server_id = safeServerId(item)};
}

[[nodiscard]] uint64_t
queryActiveDragInstanceId(const Domain::Position &tile_pos) noexcept {
  if (const ImGuiPayload *payload = ImGui::GetDragDropPayload();
      payload && payload->IsDataType(kTileStackDragPayloadType) &&
      payload->DataSize == sizeof(TileStackDragPayload)) {
    const auto *data = static_cast<const TileStackDragPayload *>(payload->Data);
    if (data->source_tile_pos == tile_pos) {
      return data->instance_id;
    }
  }
  return 0u;
}

} // namespace

void TileStackView::rebuildRows(const TileStackRenderContext &ctx,
                                const TileStackViewOptions &opts) {
  rows_.clear();
  last_stacked_count_ = ctx.tile ? ctx.tile->getItemCount() : 0u;
  if (!ctx.tile) {
    selected_instance_id_ = 0u;
    return;
  }

  const Domain::ItemDefinitionStore *store =
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;

  if (const Domain::Item *ground = ctx.tile->getGround()) {
    rows_.push_back({ground, ground->getInstanceId(), 0u, true, false});
  }
  const auto &items = ctx.tile->getItems();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i]) {
      const bool border =
          Services::Properties::isBorderItem(*items[i], store, ctx.brushes);
      rows_.push_back(
          {items[i].get(), items[i]->getInstanceId(), i, false, border});
    }
  }

  if (opts.external_selection) {
    selected_instance_id_ =
        (ctx.selected_target.kind ==
         Services::Properties::PropertyTargetKind::Item)
            ? ctx.selected_target.instance_id
            : 0u;
    return;
  }

  if (rows_.empty()) {
    selected_instance_id_ = 0u;
  } else if (selected_instance_id_ == 0u || findSelectedRow() == nullptr) {
    // Prefer topmost stacked item over ground when defaulting selection.
    selected_instance_id_ = rows_.back().instance_id;
  }
}

const TileStackView::RowEntry *TileStackView::findSelectedRow() const noexcept {
  return findRowByInstanceId(selected_instance_id_);
}

const TileStackView::RowEntry *
TileStackView::findRowByInstanceId(uint64_t id) const noexcept {
  if (id == 0u) return nullptr;
  for (const auto &row : rows_) {
    if (row.instance_id == id) return &row;
  }
  return nullptr;
}

bool TileStackView::canReorderUp(const RowEntry &row) const noexcept {
  return !row.is_ground && row.stack_index > 0u;
}

bool TileStackView::canReorderDown(const RowEntry &row,
                                   size_t stacked_count) const noexcept {
  return !row.is_ground && (row.stack_index + 1u < stacked_count);
}

bool TileStackView::isSelectedRowBorder() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && sel->is_border;
}

bool TileStackView::canMoveSelectedUp() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && canReorderUp(*sel);
}

bool TileStackView::canMoveSelectedDown() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && canReorderDown(*sel, last_stacked_count_);
}

TileStackAction TileStackView::checkItemKeyboardShortcuts() const noexcept {
  const RowEntry *selected_row = findSelectedRow();
  if (!selected_row || !selected_row->item) {
    return {};
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
    return makeRowAction(TileStackActionKind::Delete, *selected_row->item,
                         selected_row->stack_index, selected_row->is_ground);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
      ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
    return makeRowAction(TileStackActionKind::OpenProperties,
                         *selected_row->item, selected_row->stack_index,
                         selected_row->is_ground);
  }
  return {};
}

TileStackAction TileStackView::render(const TileStackRenderContext &ctx,
                                      const TileStackViewOptions &opts,
                                      float available_height) {
  TileStackAction action{};
  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  rebuildRows(ctx, opts);
  const size_t stacked_count = last_stacked_count_;
  const ImGuiStyle &style = ImGui::GetStyle();
  const uint64_t active_drag_id =
      opts.enable_drag_reorder ? queryActiveDragInstanceId(ctx.tile_pos) : 0u;

  float remaining_h =
      available_height > 0.0f ? available_height : ImGui::GetContentRegionAvail().y;

  if (opts.show_toolbar) {
    const float y0 = ImGui::GetCursorPosY();
    renderToolbar(findSelectedRow(), stacked_count, action);
    ImGui::Spacing();
    const float used_h = std::max(0.0f, ImGui::GetCursorPosY() - y0);
    remaining_h = std::max(80.0f, remaining_h - used_h);
  }

  float list_h = remaining_h;
  float ent_child_h = 0.0f;
  if (opts.always_show_entities_section) {
    const float ent_hdr_h = ImGui::GetTextLineHeightWithSpacing();
    const float max_ent_h = std::min(184.0f, remaining_h * 0.44f);
    ent_child_h = TileEntitiesSection::estimatePreferredHeight(ctx, max_ent_h);
    list_h = std::max(
        80.0f, remaining_h - ent_hdr_h - ent_child_h - style.ItemSpacing.y * 2.0f);
  }

  bool any_row_pressed = false;
  std::optional<DropIndicator> drop_indicator;
  const char *list_id = opts.list_child_id ? opts.list_child_id : "##TileStackList";
  const ImGuiChildFlags list_flags =
      opts.show_list_border ? ImGuiChildFlags_Borders
                            : ImGuiChildFlags_AlwaysUseWindowPadding;

  if (!opts.show_list_border) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
  }
  if (ImGui::BeginChild(list_id, ImVec2(0.0f, list_h), list_flags)) {
    const ImVec2 child_min = ImGui::GetWindowPos();
    const ImVec2 child_max(child_min.x + ImGui::GetWindowSize().x,
                           child_min.y + ImGui::GetWindowSize().y);
    const bool has_inline_entities =
        !opts.always_show_entities_section && TileEntitiesSection::hasAny(ctx);

    if (rows_.empty() && !has_inline_entities) {
      ImGui::Spacing();
      ImGui::TextColored(SC::MutedText(), "No items on this tile.");
    } else {
      if (!rows_.empty()) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()));
        while (clipper.Step()) {
          for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            renderRow(rows_[static_cast<size_t>(i)], stacked_count,
                      active_drag_id, any_row_pressed, drop_indicator, ctx,
                      opts, action);
          }
        }
      }
      if (drop_indicator.has_value()) {
        Visuals::drawDropInsertionBar(ImGui::GetWindowDrawList(),
                                      drop_indicator->y, drop_indicator->min_x,
                                      drop_indicator->max_x, child_min.y,
                                      child_max.y);
      }
      if (has_inline_entities) {
        TileEntitiesSection::renderInlineRows(ctx, opts, action);
      }
    }
  }
  ImGui::EndChild();
  if (!opts.show_list_border) {
    ImGui::PopStyleVar(1);
  }

  if (!any_row_pressed) {
    pressed_instance_id_ = 0u;
  }

  if (opts.always_show_entities_section) {
    ImGui::Spacing();
    TileEntitiesSection::renderSection(ctx, opts, ent_child_h, action);
  }

  if (opts.enable_drag_reorder) {
    if (const uint64_t live_drag = queryActiveDragInstanceId(ctx.tile_pos);
        live_drag != 0u) {
      if (const RowEntry *dragged_row = findRowByInstanceId(live_drag);
          dragged_row && dragged_row->item) {
        Visuals::drawDragBubbleCard(*dragged_row->item, ctx);
      }
    }
  }

  return action;
}

void TileStackView::renderToolbar(const RowEntry *selected_row,
                                  size_t stacked_count,
                                  TileStackAction &action) {
  const bool has_sel = (selected_row != nullptr && selected_row->item != nullptr);
  const bool sel_ground = has_sel && selected_row->is_ground;
  const bool can_up = has_sel && canReorderUp(*selected_row);
  const bool can_down = has_sel && canReorderDown(*selected_row, stacked_count);
  const float sp = ImGui::GetStyle().ItemSpacing.x;

  const char *up_off_tip =
      !has_sel     ? "Select an item to reorder"
      : sel_ground ? "Ground items cannot be reordered"
                   : "Cannot move item higher in stack";
  const char *down_off_tip =
      !has_sel     ? "Select an item to reorder"
      : sel_ground ? "Ground items cannot be reordered"
                   : "Cannot move item lower in stack";

  auto emit = [&](TileStackActionKind kind) {
    if (has_sel) {
      action = makeRowAction(kind, *selected_row->item,
                             selected_row->stack_index,
                             selected_row->is_ground);
    }
  };
  auto btn = [&](const char *id, const char *icon, const char *on_tip,
                 const char *off_tip, bool enabled, TileStackActionKind kind,
                 bool same_line, bool danger_text = false) {
    if (same_line) ImGui::SameLine(0.0f, sp);
    if (danger_text && enabled) {
      ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
    }
    if (Utils::RenderSquareIconButton(id, icon, enabled ? on_tip : off_tip,
                                      false, !enabled,
                                      danger_text ? SC::DANGER : SC::INFO)) {
      emit(kind);
    }
    if (danger_text && enabled) {
      ImGui::PopStyleColor(1);
    }
  };

  // Trimmed 4-icon toolbar per #3: Properties, Move Up, Move Down, Delete.
  // Select RAW, Switch Door, and Rotate live in the full PPM context menu.
  btn("TSProps", ICON_FA_SLIDERS, "Edit item properties (Enter / Double-click)",
      "Select an item to edit properties", has_sel,
      TileStackActionKind::OpenProperties, false);
  btn("TSMoveUp", ICON_FA_ARROW_UP, "Move item up in stack", up_off_tip, can_up,
      TileStackActionKind::MoveUp, true);
  btn("TSMoveDown", ICON_FA_ARROW_DOWN, "Move item down in stack", down_off_tip,
      can_down, TileStackActionKind::MoveDown, true);
  btn("TSDelete", ICON_FA_TRASH, "Delete selected item (Del)",
      "Select an item to delete", has_sel, TileStackActionKind::Delete, true,
      true);
}

void TileStackView::renderRow(
    const RowEntry &row, size_t stacked_count, uint64_t active_drag_id,
    bool &any_row_pressed, std::optional<DropIndicator> &drop_indicator,
    const TileStackRenderContext &ctx, const TileStackViewOptions &opts,
    TileStackAction &action) {
  if (!row.item) return;
  const Domain::Item &item = *row.item;
  const Domain::ItemType *type = Visuals::resolveItemType(item, ctx);
  const bool is_selected = (row.instance_id == selected_instance_id_);
  const bool is_movable = opts.enable_drag_reorder && !row.is_ground;
  const bool is_dragging_this =
      (active_drag_id != 0u && active_drag_id == row.instance_id);

  ImGui::PushID(static_cast<int>(row.instance_id & 0x7FFFFFFFu));
  ImGui::PushID(static_cast<int>((row.instance_id >> 31u) & 0x7FFFFFFFu));

  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + Visuals::kRowHeight);
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
  const bool row_clicked = ImGui::Selectable(
      "##RowSel", is_selected && !is_dragging_this,
      ImGuiSelectableFlags_AllowDoubleClick,
      ImVec2(avail_w, Visuals::kRowHeight));
  ImGui::PopStyleColor(3);
  if (row_clicked) {
    selected_instance_id_ = row.instance_id;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      action = makeRowAction(TileStackActionKind::OpenProperties, item,
                             row.stack_index, row.is_ground);
    } else if (opts.external_selection) {
      action = makeRowAction(TileStackActionKind::SelectItem, item,
                             row.stack_index, row.is_ground);
    }
  }
  const bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    selected_instance_id_ = row.instance_id;
    if (opts.external_selection && !action.hasAction()) {
      action = makeRowAction(TileStackActionKind::SelectItem, item,
                             row.stack_index, row.is_ground);
    }
  }

  Visuals::drawRowChrome(
      dl, row_min, row_max,
      Visuals::RowChromeParams{
          .is_selected = is_selected && !is_dragging_this,
          .is_hovered = is_hovered,
          .is_border = row.is_border,
          .is_dragging = is_dragging_this,
      });

  float lift_y = 0.0f;
  if (is_movable && !is_dragging_this && ImGui::IsItemActive() &&
      ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    any_row_pressed = true;
    const double now = ImGui::GetTime();
    if (pressed_instance_id_ != row.instance_id) {
      pressed_instance_id_ = row.instance_id;
      press_start_time_ = now;
    }
    const float elapsed =
        static_cast<float>(std::max(0.0, now - press_start_time_));
    const float hold_t = std::clamp(elapsed / 0.12f, 0.20f, 1.0f);
    const float pulse = 0.5f + 0.5f * std::sin(elapsed * 10.0f);
    Visuals::drawPressHoldLiftChrome(dl, row_min, row_max, hold_t, pulse);
    lift_y = -std::round(1.5f * hold_t);
  }

  if (is_dragging_this) {
    Visuals::drawDragGhostChrome(dl, row_min, row_max);
  }

  Visuals::drawItemRowContent(
      dl, row_min, row_max, item, type,
      Visuals::RowVisualParams{
          .is_ground = row.is_ground,
          .is_border = row.is_border,
          .is_hovered = is_hovered,
          .is_selected = is_selected && !is_dragging_this,
          .lift_y = lift_y,
          .content_alpha = is_dragging_this ? 0.35f : 1.0f,
      },
      ctx);

  if (is_movable &&
      ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
    selected_instance_id_ = row.instance_id;
    const TileStackDragPayload payload{
        .instance_id = row.instance_id,
        .source_stack_index = row.stack_index,
        .source_tile_pos = ctx.tile_pos,
    };
    ImGui::SetDragDropPayload(kTileStackDragPayloadType, &payload,
                              sizeof(payload));
    ImGui::EndDragDropSource();
  }

  if (is_movable && ImGui::BeginDragDropTarget()) {
    constexpr ImGuiDragDropFlags kAcceptFlags =
        ImGuiDragDropFlags_AcceptBeforeDelivery |
        ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
    if (const ImGuiPayload *p =
            ImGui::AcceptDragDropPayload(kTileStackDragPayloadType, kAcceptFlags);
        p && p->DataSize == sizeof(TileStackDragPayload)) {
      const auto *drag = static_cast<const TileStackDragPayload *>(p->Data);
      if (drag->source_tile_pos == ctx.tile_pos) {
        const bool insert_before =
            ImGui::GetMousePos().y < (row_min.y + row_max.y) * 0.5f;
        const size_t raw_slot =
            insert_before ? row.stack_index : (row.stack_index + 1u);
        const bool is_noop = (raw_slot == drag->source_stack_index ||
                              raw_slot == drag->source_stack_index + 1u);
        if (!is_noop) {
          drop_indicator = DropIndicator{
              .y = insert_before ? row_min.y : row_max.y,
              .min_x = row_min.x,
              .max_x = row_max.x,
          };
          if (p->IsDelivery()) {
            const size_t target_idx = (raw_slot > drag->source_stack_index)
                                          ? (raw_slot - 1u)
                                          : raw_slot;
            action = TileStackAction{
                .kind = TileStackActionKind::MoveItemToIndex,
                .item_instance_id = drag->instance_id,
                .stack_index = drag->source_stack_index,
                .is_ground = false,
                .server_id = 0u,
                .target_stack_index = target_idx,
            };
          }
        }
      }
    }
    ImGui::EndDragDropTarget();
  }

  TileStackContextMenu::renderItemRowContextMenu(
      item, type, row.stack_index, row.is_ground, canReorderUp(row),
      canReorderDown(row, stacked_count), ctx, pressed_submenu_header_id_,
      action);

  ImGui::PopID();
  ImGui::PopID();
}

} // namespace MapEditor::UI::Properties
