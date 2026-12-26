#include "UI/Dialogs/Properties/BrowseFieldDialog.h"

#include "Core/Config.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"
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
constexpr float kRowHeight = 38.0f;
constexpr float kIconBoxSize = 32.0f;

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const BrowseFieldDialog::RenderContext &ctx) noexcept {
  if (const auto *t = item.getType()) return t;
  return ctx.client_data
             ? ctx.client_data->getItemTypeByServerId(item.getServerId())
             : nullptr;
}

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

void drawRowIcon(ImDrawList *dl, const Domain::Item &item,
                 const Domain::ItemType *type, ImVec2 icon_min,
                 const BrowseFieldDialog::RenderContext &ctx) {
  const ImVec2 icon_max(icon_min.x + kIconBoxSize, icon_min.y + kIconBoxSize);
  dl->AddRectFilled(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_FrameBg), 2.0f);
  dl->AddRect(icon_min, icon_max, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);

  const ImVec2 inner_min(icon_min.x + 2.0f, icon_min.y + 2.0f);
  const ImVec2 inner_max(icon_max.x - 2.0f, icon_max.y - 2.0f);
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
    if (const auto *tex = Utils::GetItemPreview(*ctx.sprite_manager, type, sub, 0);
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

[[nodiscard]] std::string formatBadges(const Domain::Item &item,
                                       const Domain::ItemType *type,
                                       bool is_ground) {
  std::string out;
  auto add = [&](std::string_view tag) {
    if (!out.empty()) out += ' ';
    out.append(tag);
  };
  if (is_ground) add("[GND]");
  if (type && type->isStackable() && item.getCount() > 1u) add(std::format("x{}", item.getCount()));
  if (item.getCharges() > 0u) add(std::format("Chg:{}", item.getCharges()));
  if (item.getActionId() > 0u) add(std::format("AID:{}", item.getActionId()));
  if (item.getUniqueId() > 0u) add(std::format("UID:{}", item.getUniqueId()));
  if (item.getDoorId() > 0u) add(std::format("Door:{}", item.getDoorId()));
  if (item.getTeleportDestination() != nullptr) add("[TP]");
  if (item.isContainer()) add(std::format("[Cont:{}]", item.getContainerItems().size()));
  if (!item.getText().empty()) add("[Text]");
  if (item.getTier() > 0u) add(std::format("T{}", item.getTier()));
  return out;
}

} // namespace

void BrowseFieldDialog::rebuildRows(const Domain::Tile *tile) {
  rows_.clear();
  if (!tile) {
    selected_instance_id_ = 0u;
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
  if (rows_.empty()) {
    selected_instance_id_ = 0u;
  } else if (selected_instance_id_ == 0u || findSelectedRow() == nullptr) {
    selected_instance_id_ = rows_.front().instance_id;
  }
}

const BrowseFieldDialog::RowEntry *
BrowseFieldDialog::findSelectedRow() const noexcept {
  for (const auto &row : rows_) {
    if (row.instance_id == selected_instance_id_ && row.instance_id != 0u) {
      return &row;
    }
  }
  return nullptr;
}

BrowseFieldAction BrowseFieldDialog::render(const RenderContext &ctx) {
  BrowseFieldAction action{};
  if (!is_open_) return action;

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  rebuildRows(ctx.tile);
  const size_t stacked_count = ctx.tile ? ctx.tile->getItemCount() : 0u;

  if (just_opened_) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(430.0f, 440.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }
  ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 260.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool open_flag = is_open_;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

  if (ImGui::Begin("Browse Field###BrowseFieldDialog", &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();

    {
      Typography::ScopedFont bold_f(Typography::Role::Body, Typography::Weight::Bold);
      const std::string hdr = std::format("Tile ({}, {}, {})", ctx.tile_pos.x,
                                          ctx.tile_pos.y, ctx.tile_pos.z);
      ImGui::TextColored(SC::HeaderText(), "%s", hdr.c_str());
    }
    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const std::string cnt =
          rows_.empty()
              ? std::string("Empty tile")
              : std::format("{} {}", rows_.size(),
                            rows_.size() == 1u ? "item" : "items");
      const float avail_x = ImGui::GetContentRegionAvail().x;
      const float txt_w = ImGui::CalcTextSize(cnt.c_str()).x;
      if (avail_x > txt_w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
      ImGui::TextColored(SC::MutedText(), "%s", cnt.c_str());
    }

    ImGui::Spacing();
    const RowEntry *selected_row = findSelectedRow();
    renderToolbar(ctx, selected_row, stacked_count, action);
    ImGui::Spacing();

    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    const float list_h =
        std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_h);

    if (ImGui::BeginChild("##BrowseFieldList", ImVec2(0.0f, list_h),
                          ImGuiChildFlags_Borders)) {
      if (rows_.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(SC::MutedText(), "No items on this tile.");
      } else {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()), kRowHeight);
        while (clipper.Step()) {
          for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            renderRow(rows_[static_cast<size_t>(i)], stacked_count, ctx, action);
          }
        }
      }
    }
    ImGui::EndChild();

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
          action = makeRowAction(BrowseFieldActionKind::Delete, *selected_row->item,
                                 selected_row->stack_index, selected_row->is_ground);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
          action = makeRowAction(BrowseFieldActionKind::OpenProperties, *selected_row->item,
                                 selected_row->stack_index, selected_row->is_ground);
        }
      }
    }
  }
  ImGui::End();

  if (!open_flag && !action.hasAction()) action.kind = BrowseFieldActionKind::Close;
  if (action.kind == BrowseFieldActionKind::Close) is_open_ = false;
  return action;
}

void BrowseFieldDialog::renderToolbar(const RenderContext &ctx,
                                      const RowEntry *selected_row,
                                      size_t stacked_count,
                                      BrowseFieldAction &action) {
  const bool has_sel = (selected_row != nullptr && selected_row->item != nullptr);
  const bool can_up = has_sel && !selected_row->is_ground && selected_row->stack_index > 0u;
  const bool can_down = has_sel && !selected_row->is_ground &&
                        (selected_row->stack_index + 1u < stacked_count);
  const float sp = ImGui::GetStyle().ItemSpacing.x;

  auto emit = [&](BrowseFieldActionKind kind) {
    if (has_sel) {
      action = makeRowAction(kind, *selected_row->item, selected_row->stack_index,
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
      "Select an item to edit properties", has_sel, BrowseFieldActionKind::OpenProperties, false);
  btn("BFMoveUp", ICON_FA_ARROW_UP, "Move item up in stack",
      "Cannot move item higher in stack", can_up, BrowseFieldActionKind::MoveUp, true);
  btn("BFMoveDown", ICON_FA_ARROW_DOWN, "Move item down in stack",
      "Cannot move item lower in stack", can_down, BrowseFieldActionKind::MoveDown, true);
  btn("BFSelectRaw", ICON_FA_EYE_DROPPER, "Select RAW brush for item",
      "RAW brush unavailable for selection", has_sel && ctx.selected_can_select_raw,
      BrowseFieldActionKind::SelectRaw, true);
  btn("BFSwitchDoor", ICON_FA_DOOR_OPEN, "Switch door state (open/closed)",
      "Selected item is not a switchable door", has_sel && ctx.selected_can_switch_door,
      BrowseFieldActionKind::SwitchDoor, true);
  btn("BFRotate", ICON_FA_ROTATE_RIGHT, "Rotate item",
      "Selected item cannot be rotated", has_sel && ctx.selected_can_rotate,
      BrowseFieldActionKind::Rotate, true);
  btn("BFDelete", ICON_FA_TRASH, "Delete selected item (Del)",
      "Select an item to delete", has_sel, BrowseFieldActionKind::Delete, true, SC::DANGER);
}

void BrowseFieldDialog::renderRow(const RowEntry &row, size_t stacked_count,
                                  const RenderContext &ctx,
                                  BrowseFieldAction &action) {
  if (!row.item) return;
  const Domain::Item &item = *row.item;
  const Domain::ItemType *type = resolveItemType(item, ctx);
  const bool is_selected = (row.instance_id == selected_instance_id_);

  ImGui::PushID(static_cast<int>(row.instance_id & 0x7FFFFFFFu));
  ImGui::PushID(static_cast<int>((row.instance_id >> 31u) & 0x7FFFFFFFu));

  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);

  if (ImGui::Selectable("##RowSel", is_selected,
                        ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(avail_w, kRowHeight))) {
    selected_instance_id_ = row.instance_id;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      action = makeRowAction(BrowseFieldActionKind::OpenProperties, item,
                             row.stack_index, row.is_ground);
    }
  }
  if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    selected_instance_id_ = row.instance_id;
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 row_max(row_min.x + avail_w, row_min.y + kRowHeight);
  dl->PushClipRect(row_min, row_max, true);

  const float icon_y = std::floor(row_min.y + (kRowHeight - kIconBoxSize) * 0.5f);
  drawRowIcon(dl, item, type, ImVec2(row_min.x + 4.0f, icon_y), ctx);

  const float text_x = row_min.x + 4.0f + kIconBoxSize + 8.0f;
  const std::string name = (type && !type->name.empty())
                               ? type->name
                               : std::format("Item #{}", item.getServerId());
  {
    Typography::ScopedFont bold_f(Typography::Role::Body, Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), name.c_str());
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const std::string badges = formatBadges(item, type, row.is_ground);
    const std::string meta = badges.empty()
                                 ? std::format("SID: {}", item.getServerId())
                                 : std::format("SID: {}  {}", item.getServerId(), badges);
    const float meta_y = std::floor(row_max.y - ImGui::GetTextLineHeight() - 3.0f);
    dl->AddText(ImVec2(text_x, meta_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()), meta.c_str());
  }
  dl->PopClipRect();

  if (ImGui::BeginPopupContextItem("##RowCtx")) {
    const bool can_up = !row.is_ground && row.stack_index > 0u;
    const bool can_down = !row.is_ground && (row.stack_index + 1u < stacked_count);
    const bool can_raw = !item.isInvalidOtbmItem() && safeServerId(item) > 0u;
    const bool can_rot =
        is_selected ? ctx.selected_can_rotate : (type != nullptr && type->rotateTo != 0u);
    const bool can_door =
        is_selected ? ctx.selected_can_switch_door : (type != nullptr && type->isDoor());

    auto itemMenu = [&](const char *lbl, BrowseFieldActionKind kind, bool enabled = true) {
      if (ImGui::MenuItem(lbl, nullptr, false, enabled)) {
        action = makeRowAction(kind, item, row.stack_index, row.is_ground);
      }
    };
    itemMenu(ICON_FA_SLIDERS " Properties...", BrowseFieldActionKind::OpenProperties);
    itemMenu(ICON_FA_EYE_DROPPER " Select RAW", BrowseFieldActionKind::SelectRaw, can_raw);
    itemMenu(ICON_FA_DOOR_OPEN " Switch Door", BrowseFieldActionKind::SwitchDoor, can_door);
    itemMenu(ICON_FA_ROTATE_RIGHT " Rotate", BrowseFieldActionKind::Rotate, can_rot);
    ImGui::Separator();
    itemMenu(ICON_FA_ARROW_UP " Move Up", BrowseFieldActionKind::MoveUp, can_up);
    itemMenu(ICON_FA_ARROW_DOWN " Move Down", BrowseFieldActionKind::MoveDown, can_down);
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
