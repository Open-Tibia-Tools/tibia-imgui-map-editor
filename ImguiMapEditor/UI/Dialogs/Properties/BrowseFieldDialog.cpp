#include "UI/Dialogs/Properties/BrowseFieldDialog.h"

#include "Core/Config.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Properties/BrowseFieldDragVisuals.h"
#include "UI/Dialogs/Properties/BrowseFieldEntitiesSection.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
namespace Visuals = BrowseFieldDragVisuals;
constexpr const char *kDragPayloadType = "TME_BROWSE_FIELD_ITEM";

struct BrowseFieldDragPayload {
  uint64_t instance_id = 0u;
  size_t source_stack_index = 0u;
};

[[nodiscard]] uint16_t safeServerId(const Domain::Item &item) noexcept {
  const uint32_t sid = item.getServerId();
  return (sid > 0u && sid <= 0xFFFFu) ? static_cast<uint16_t>(sid) : uint16_t{0};
}

[[nodiscard]] BrowseFieldAction
makeRowAction(BrowseFieldActionKind kind, const Domain::Item &item,
              size_t stack_index, bool is_ground) noexcept {
  return {.kind = kind,
          .item_instance_id = item.getInstanceId(),
          .stack_index = stack_index,
          .is_ground = is_ground,
          .server_id = safeServerId(item)};
}

[[nodiscard]] uint64_t queryActiveDragInstanceId() noexcept {
  if (const ImGuiPayload *payload = ImGui::GetDragDropPayload();
      payload && payload->IsDataType(kDragPayloadType) &&
      payload->DataSize == sizeof(BrowseFieldDragPayload)) {
    return static_cast<const BrowseFieldDragPayload *>(payload->Data)
        ->instance_id;
  }
  return 0u;
}

} // namespace

void BrowseFieldDialog::rebuildRows(const RenderContext &ctx) {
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
  if (rows_.empty()) {
    selected_instance_id_ = 0u;
  } else if (selected_instance_id_ == 0u || findSelectedRow() == nullptr) {
    selected_instance_id_ = rows_.front().instance_id;
  }
}

const BrowseFieldDialog::RowEntry *
BrowseFieldDialog::findSelectedRow() const noexcept {
  return findRowByInstanceId(selected_instance_id_);
}

const BrowseFieldDialog::RowEntry *
BrowseFieldDialog::findRowByInstanceId(uint64_t id) const noexcept {
  if (id == 0u) return nullptr;
  for (const auto &row : rows_) {
    if (row.instance_id == id) return &row;
  }
  return nullptr;
}

bool BrowseFieldDialog::isStackIndexBorder(size_t stack_index) const noexcept {
  for (const auto &row : rows_) {
    if (!row.is_ground && row.stack_index == stack_index) {
      return row.is_border;
    }
  }
  return false;
}

bool BrowseFieldDialog::areInSameMovableRun(size_t idx_a,
                                            size_t idx_b) const noexcept {
  const size_t lo = std::min(idx_a, idx_b);
  const size_t hi = std::max(idx_a, idx_b);
  for (size_t i = lo; i <= hi; ++i) {
    if (isStackIndexBorder(i)) return false;
  }
  return true;
}

bool BrowseFieldDialog::canReorderUp(const RowEntry &row) const noexcept {
  return !row.is_ground && !row.is_border && row.stack_index > 0u &&
         !isStackIndexBorder(row.stack_index - 1u);
}

bool BrowseFieldDialog::canReorderDown(const RowEntry &row,
                                       size_t stacked_count) const noexcept {
  return !row.is_ground && !row.is_border &&
         (row.stack_index + 1u < stacked_count) &&
         !isStackIndexBorder(row.stack_index + 1u);
}

bool BrowseFieldDialog::isSelectedRowBorder() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && sel->is_border;
}

bool BrowseFieldDialog::canMoveSelectedUp() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && canReorderUp(*sel);
}

bool BrowseFieldDialog::canMoveSelectedDown() const noexcept {
  const RowEntry *sel = findSelectedRow();
  return sel != nullptr && canReorderDown(*sel, last_stacked_count_);
}

BrowseFieldAction BrowseFieldDialog::render(const RenderContext &ctx) {
  BrowseFieldAction action{};
  if (!is_open_) return action;

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  rebuildRows(ctx);
  const size_t stacked_count = last_stacked_count_;

  if (just_opened_) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(450.0f, 520.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }
  ImGui::SetNextWindowSizeConstraints(ImVec2(340.0f, 320.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool open_flag = is_open_;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;
  uint64_t active_drag_id = queryActiveDragInstanceId();

  if (ImGui::Begin("Browse Field###BrowseFieldDialog", &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();

    {
      Typography::ScopedFont bold_f(Typography::Role::Body,
                                    Typography::Weight::Bold);
      const std::string hdr = std::format("Tile ({}, {}, {})", ctx.tile_pos.x,
                                          ctx.tile_pos.y, ctx.tile_pos.z);
      ImGui::TextColored(SC::HeaderText(), "%s", hdr.c_str());
    }
    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const std::string cnt =
          rows_.empty() ? std::string("Empty tile")
                        : std::format("{} {}", rows_.size(),
                                      rows_.size() == 1u ? "item" : "items");
      const float avail_x = ImGui::GetContentRegionAvail().x;
      const float txt_w = ImGui::CalcTextSize(cnt.c_str()).x;
      if (avail_x > txt_w) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
      }
      ImGui::TextColored(SC::MutedText(), "%s", cnt.c_str());
    }

    ImGui::Spacing();
    const RowEntry *selected_row = findSelectedRow();
    renderToolbar(ctx, selected_row, stacked_count, action);
    ImGui::Spacing();

    const BrowseFieldEntitiesSection::Context ent_ctx{
        .map = ctx.map,
        .tile = ctx.tile,
        .tile_pos = ctx.tile_pos,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
    };
    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    const float ent_hdr_h = ImGui::GetTextLineHeightWithSpacing();
    const float avail_body_h =
        std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);
    const float max_ent_h = std::min(148.0f, avail_body_h * 0.42f);
    const float ent_child_h =
        BrowseFieldEntitiesSection::estimatePreferredHeight(ent_ctx, max_ent_h);
    const float list_h = std::max(
        96.0f,
        avail_body_h - ent_hdr_h - ent_child_h - style.ItemSpacing.y * 2.0f);

    bool any_row_pressed = false;
    std::optional<DropIndicator> drop_indicator;

    if (ImGui::BeginChild("##BrowseFieldList", ImVec2(0.0f, list_h),
                          ImGuiChildFlags_Borders)) {
      const ImVec2 child_min = ImGui::GetWindowPos();
      const ImVec2 child_max(child_min.x + ImGui::GetWindowSize().x,
                             child_min.y + ImGui::GetWindowSize().y);
      if (rows_.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(SC::MutedText(), "No items on this tile.");
      } else {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()));
        while (clipper.Step()) {
          for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            renderRow(rows_[static_cast<size_t>(i)], stacked_count,
                      active_drag_id, any_row_pressed, drop_indicator, ctx,
                      action);
          }
        }
      }
      if (drop_indicator.has_value()) {
        Visuals::drawDropInsertionBar(ImGui::GetWindowDrawList(),
                                      drop_indicator->y, drop_indicator->min_x,
                                      drop_indicator->max_x, child_min.y,
                                      child_max.y);
      }
    }
    ImGui::EndChild();

    if (!any_row_pressed) {
      pressed_instance_id_ = 0u;
    }

    ImGui::Spacing();
    BrowseFieldEntitiesSection::render(ent_ctx, ent_child_h, action);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(action);

    if (!action.hasAction() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
      selected_row = findSelectedRow();
      if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        action.kind = BrowseFieldActionKind::Close;
      } else if (selected_row && selected_row->item) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
          action = makeRowAction(BrowseFieldActionKind::Delete,
                                 *selected_row->item, selected_row->stack_index,
                                 selected_row->is_ground);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
          action = makeRowAction(BrowseFieldActionKind::OpenProperties,
                                 *selected_row->item, selected_row->stack_index,
                                 selected_row->is_ground);
        }
      }
    }
  }
  ImGui::End();

  if (const uint64_t live_drag = queryActiveDragInstanceId(); live_drag != 0u) {
    if (const RowEntry *dragged_row = findRowByInstanceId(live_drag);
        dragged_row && dragged_row->item) {
      Visuals::drawDragBubbleCard(*dragged_row->item, ctx);
    }
  }

  if (!open_flag && !action.hasAction()) {
    action.kind = BrowseFieldActionKind::Close;
  }
  if (action.kind == BrowseFieldActionKind::Close) {
    close();
  }
  return action;
}

void BrowseFieldDialog::renderToolbar(const RenderContext &ctx,
                                      const RowEntry *selected_row,
                                      size_t stacked_count,
                                      BrowseFieldAction &action) {
  const bool has_sel = (selected_row != nullptr && selected_row->item != nullptr);
  const bool sel_border = has_sel && selected_row->is_border;
  const bool sel_ground = has_sel && selected_row->is_ground;
  const bool can_up = has_sel && canReorderUp(*selected_row);
  const bool can_down = has_sel && canReorderDown(*selected_row, stacked_count);
  const float sp = ImGui::GetStyle().ItemSpacing.x;

  const char *up_off_tip =
      !has_sel     ? "Select an item to reorder"
      : sel_border ? "Border items cannot be reordered"
      : sel_ground ? "Ground items cannot be reordered"
      : (selected_row->stack_index > 0u &&
         isStackIndexBorder(selected_row->stack_index - 1u))
          ? "Cannot move item past locked border items"
          : "Cannot move item higher in stack";
  const char *down_off_tip =
      !has_sel     ? "Select an item to reorder"
      : sel_border ? "Border items cannot be reordered"
      : sel_ground ? "Ground items cannot be reordered"
      : (selected_row->stack_index + 1u < stacked_count &&
         isStackIndexBorder(selected_row->stack_index + 1u))
          ? "Cannot move item past locked border items"
          : "Cannot move item lower in stack";

  auto emit = [&](BrowseFieldActionKind kind) {
    if (has_sel) {
      action = makeRowAction(kind, *selected_row->item,
                             selected_row->stack_index,
                             selected_row->is_ground);
    }
  };
  auto btn = [&](const char *id, const char *icon, const char *on_tip,
                 const char *off_tip, bool enabled, BrowseFieldActionKind kind,
                 bool same_line, const ImVec4 &accent = SC::INFO) {
    if (same_line) ImGui::SameLine(0.0f, sp);
    if (Utils::RenderSquareIconButton(id, icon, enabled ? on_tip : off_tip,
                                      false, !enabled, accent)) {
      emit(kind);
    }
  };

  btn("BFProps", ICON_FA_SLIDERS, "Edit item properties (Enter / Double-click)",
      "Select an item to edit properties", has_sel,
      BrowseFieldActionKind::OpenProperties, false);
  btn("BFMoveUp", ICON_FA_ARROW_UP, "Move item up in stack", up_off_tip, can_up,
      BrowseFieldActionKind::MoveUp, true);
  btn("BFMoveDown", ICON_FA_ARROW_DOWN, "Move item down in stack", down_off_tip,
      can_down, BrowseFieldActionKind::MoveDown, true);
  btn("BFSelectRaw", ICON_FA_EYE_DROPPER, "Select RAW brush for item",
      "RAW brush unavailable for selection",
      has_sel && ctx.selected_can_select_raw, BrowseFieldActionKind::SelectRaw,
      true);
  btn("BFSwitchDoor", ICON_FA_DOOR_OPEN, "Switch door state (open/closed)",
      "Selected item is not a switchable door",
      has_sel && ctx.selected_can_switch_door,
      BrowseFieldActionKind::SwitchDoor, true);
  btn("BFRotate", ICON_FA_ROTATE_RIGHT, "Rotate item",
      "Selected item cannot be rotated", has_sel && ctx.selected_can_rotate,
      BrowseFieldActionKind::Rotate, true);
  btn("BFDelete", ICON_FA_TRASH, "Delete selected item (Del)",
      "Select an item to delete", has_sel, BrowseFieldActionKind::Delete, true,
      SC::DANGER);
}

void BrowseFieldDialog::renderRow(
    const RowEntry &row, size_t stacked_count, uint64_t active_drag_id,
    bool &any_row_pressed, std::optional<DropIndicator> &drop_indicator,
    const RenderContext &ctx, BrowseFieldAction &action) {
  if (!row.item) return;
  const Domain::Item &item = *row.item;
  const Domain::ItemType *type = Visuals::resolveItemType(item, ctx);
  const bool is_selected = (row.instance_id == selected_instance_id_);
  const bool is_movable = !row.is_ground && !row.is_border;
  const bool is_dragging_this =
      (active_drag_id != 0u && active_drag_id == row.instance_id);

  ImGui::PushID(static_cast<int>(row.instance_id & 0x7FFFFFFFu));
  ImGui::PushID(static_cast<int>((row.instance_id >> 31u) & 0x7FFFFFFFu));

  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + Visuals::kRowHeight);
  ImDrawList *dl = ImGui::GetWindowDrawList();

  if (row.is_border) {
    const ImVec4 tint =
        SC::FieldTint(SC::WARNING, SC::IsLightTheme() ? 0.13f : 0.11f);
    dl->AddRectFilled(row_min, row_max, ImGui::ColorConvertFloat4ToU32(tint),
                      2.0f);
  }

  if (ImGui::Selectable("##RowSel", is_selected && !is_dragging_this,
                        ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(avail_w, Visuals::kRowHeight))) {
    selected_instance_id_ = row.instance_id;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      action = makeRowAction(BrowseFieldActionKind::OpenProperties, item,
                             row.stack_index, row.is_ground);
    }
  }
  const bool is_hovered =
      ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    selected_instance_id_ = row.instance_id;
  }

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
          .lift_y = lift_y,
          .content_alpha = is_dragging_this ? 0.35f : 1.0f,
      },
      ctx);

  if (is_movable &&
      ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
    selected_instance_id_ = row.instance_id;
    const BrowseFieldDragPayload payload{
        .instance_id = row.instance_id,
        .source_stack_index = row.stack_index,
    };
    ImGui::SetDragDropPayload(kDragPayloadType, &payload, sizeof(payload));
    ImGui::EndDragDropSource();
  }

  if (is_movable && ImGui::BeginDragDropTarget()) {
    constexpr ImGuiDragDropFlags kAcceptFlags =
        ImGuiDragDropFlags_AcceptBeforeDelivery |
        ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
    if (const ImGuiPayload *p =
            ImGui::AcceptDragDropPayload(kDragPayloadType, kAcceptFlags);
        p && p->DataSize == sizeof(BrowseFieldDragPayload)) {
      const auto *drag = static_cast<const BrowseFieldDragPayload *>(p->Data);
      if (areInSameMovableRun(drag->source_stack_index, row.stack_index)) {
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
            action = BrowseFieldAction{
                .kind = BrowseFieldActionKind::MoveItemToIndex,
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

  if (ImGui::BeginPopupContextItem("##RowCtx")) {
    const bool can_up = canReorderUp(row);
    const bool can_down = canReorderDown(row, stacked_count);
    const bool can_raw = !item.isInvalidOtbmItem() && safeServerId(item) > 0u;
    const bool can_rot =
        is_selected ? ctx.selected_can_rotate
                    : (type != nullptr && type->rotateTo != 0u);
    const bool can_door =
        is_selected ? ctx.selected_can_switch_door
                    : (type != nullptr && type->isDoor());

    auto itemMenu = [&](const char *lbl, BrowseFieldActionKind kind,
                        bool enabled = true,
                        const char *disabled_tip = nullptr) {
      if (ImGui::MenuItem(lbl, nullptr, false, enabled)) {
        action = makeRowAction(kind, item, row.stack_index, row.is_ground);
      }
      if (!enabled && disabled_tip) {
        Utils::SetTooltipOnHover(disabled_tip,
                                 ImGuiHoveredFlags_AllowWhenDisabled);
      }
    };
    const char *lock_tip =
        row.is_border ? "Border items cannot be reordered" : nullptr;
    itemMenu(ICON_FA_SLIDERS " Properties...",
             BrowseFieldActionKind::OpenProperties);
    itemMenu(ICON_FA_EYE_DROPPER " Select RAW",
             BrowseFieldActionKind::SelectRaw, can_raw);
    itemMenu(ICON_FA_DOOR_OPEN " Switch Door",
             BrowseFieldActionKind::SwitchDoor, can_door);
    itemMenu(ICON_FA_ROTATE_RIGHT " Rotate", BrowseFieldActionKind::Rotate,
             can_rot);
    ImGui::Separator();
    itemMenu(ICON_FA_ARROW_UP " Move Up", BrowseFieldActionKind::MoveUp, can_up,
             lock_tip);
    itemMenu(ICON_FA_ARROW_DOWN " Move Down", BrowseFieldActionKind::MoveDown,
             can_down, lock_tip);
    ImGui::Separator();
    itemMenu(ICON_FA_TRASH " Delete", BrowseFieldActionKind::Delete);
    ImGui::EndPopup();
  }

  ImGui::PopID();
  ImGui::PopID();
}

void BrowseFieldDialog::renderFooter(BrowseFieldAction &action) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const char *close_label = "Close";
  const float button_width = std::max(
      Config::UI::MODAL_BUTTON_W,
      ImGui::CalcTextSize(close_label).x + style.FramePadding.x * 2.0f + 16.0f);
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - button_width);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);
  if (ImGui::Button(close_label, ImVec2(button_width, 0.0f))) {
    action.kind = BrowseFieldActionKind::Close;
  }
  Utils::SetTooltipOnHover("Close Browse Field (Esc)");
}

} // namespace MapEditor::UI
