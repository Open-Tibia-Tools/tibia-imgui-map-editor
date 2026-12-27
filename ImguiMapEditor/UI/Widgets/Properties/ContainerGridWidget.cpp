#include "UI/Widgets/Properties/ContainerGridWidget.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/DragDropUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kSlotPad = 3.0f;
constexpr float kSlotSpacing = 3.0f;
constexpr float kGridPad = 5.0f;

[[nodiscard]] constexpr const char *
resolveDragPayloadType(bool dockable_mode) noexcept {
  return dockable_mode ? kContainerSlotDragPayloadInline
                       : kContainerSlotDragPayloadStack;
}

[[nodiscard]] const Domain::ItemType *
resolveType(const Domain::Item &item, const ContainerGridContext &ctx) noexcept {
  if (const Domain::ItemType *t = item.getType()) return t;
  return ctx.client_data ? ctx.client_data->getItemTypeByServerId(item.getServerId()) : nullptr;
}

template <size_t N>
[[nodiscard]] std::string_view
formatItemNameToStack(std::array<char, N> &buf, const Domain::Item &item,
                      const Domain::ItemType *type) {
  if (type && !type->name.empty()) {
    return type->name;
  }
  return MapEditor::Utils::formatToStack(buf, "Item #{}", item.getServerId());
}

[[nodiscard]] ItemSlotIconContext
makeIconContext(const ContainerGridContext &ctx) noexcept {
  return {.client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .technical_items = ctx.technical_items};
}

void drawStackCountBadge(ImDrawList *dl, ImVec2 slot_min, ImVec2 slot_max, uint16_t count) {
  Typography::ScopedFont small_f(Typography::Role::Small);
  std::array<char, 16> buf{};
  const std::string_view txt = MapEditor::Utils::formatToStack(buf, "{}", count);

  const ImVec2 tsz = ImGui::CalcTextSize(txt.data(), txt.data() + txt.size());
  const ImVec2 p_max(slot_max.x - 1.0f, slot_max.y - 1.0f);
  const ImVec2 p_min(std::max(slot_min.x + 1.0f, p_max.x - tsz.x - 4.0f),
                     std::max(slot_min.y + 1.0f, p_max.y - tsz.y - 1.0f));
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
  bg.w = 0.82f;
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->AddText(ImVec2(std::floor(p_min.x + 2.0f), std::floor(p_min.y)),
              ImGui::ColorConvertFloat4ToU32(SemanticColors::TextPrimary()),
              txt.data(), txt.data() + txt.size());
}

void drawNestedContainerCornerMark(ImDrawList *dl, ImVec2 slot_max, float slot_min_y, bool large) {
  const float tri = large ? 9.0f : 6.0f;
  const ImVec2 tr(slot_max.x - 1.0f, slot_min_y + 1.0f);
  dl->AddTriangleFilled(tr, ImVec2(tr.x - tri, tr.y), ImVec2(tr.x, tr.y + tri),
                        ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText()));
}

void drawHeaderTitleAndStats(ImDrawList *dl, ImVec2 hdr_min, ImVec2 hdr_max, float focus_w,
                             const Domain::Item &container, const Domain::ItemType *type,
                             size_t used, uint16_t capacity, const ContainerGridContext &ctx,
                             const ContainerGridOptions &opts) {
  const float hdr_h = hdr_max.y - hdr_min.y;
  dl->PushClipRect(hdr_min, ImVec2(hdr_min.x + focus_w - 2.0f, hdr_max.y), true);
  constexpr float kMiniIcon = 16.0f;
  const float ix = hdr_min.x + 6.0f;
  const float iy = std::floor(hdr_min.y + (hdr_h - kMiniIcon) * 0.5f);
  renderItemSlotIcon(dl, container, type, ImVec2(ix, iy),
                     ImVec2(ix + kMiniIcon, iy + kMiniIcon),
                     makeIconContext(ctx));

  float cx = ix + kMiniIcon + 6.0f;
  {
    Typography::ScopedFont f(Typography::Role::Body,
                             opts.is_container_active ? Typography::Weight::Bold : Typography::Weight::Regular);
    std::array<char, 48> name_buf{};
    const std::string_view name = formatItemNameToStack(name_buf, container, type);
    const ImVec2 nsz = ImGui::CalcTextSize(name.data(), name.data() + name.size());
    dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - nsz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SemanticColors::HeaderText()),
                name.data(), name.data() + name.size());
    cx += nsz.x + 6.0f;
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    if (opts.parent_slot_index.has_value()) {
      std::array<char, 32> tag_buf{};
      const std::string_view tag =
          MapEditor::Utils::formatToStack(tag_buf, "[Slot {}]", *opts.parent_slot_index + 1u);
      const ImVec2 tsz = ImGui::CalcTextSize(tag.data(), tag.data() + tag.size());
      dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - tsz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()),
                  tag.data(), tag.data() + tag.size());
      cx += tsz.x + 6.0f;
    }
    std::array<char, 32> cap_buf{};
    const std::string_view cap =
        MapEditor::Utils::formatToStack(cap_buf, "{}/{}", used, capacity);
    const ImVec2 csz = ImGui::CalcTextSize(cap.data(), cap.data() + cap.size());
    const ImVec4 col = (used >= capacity && capacity > 0u) ? SemanticColors::WarningText() : SemanticColors::MutedText();
    dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - csz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(col),
                cap.data(), cap.data() + cap.size());
  }
  dl->PopClipRect();
}

[[nodiscard]] ContainerGridAction renderContainerHeader(
    const Domain::Item &container, const Domain::ItemType *type, size_t used, uint16_t capacity,
    float panel_w, const ContainerGridContext &ctx, const ContainerGridOptions &opts) {
  ContainerGridAction action{};
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kBtnSp = 3.0f;
  constexpr float kPad = 4.0f;
  const float hdr_h = btn_sz + kPad * 2.0f;

  const int right_btns = (opts.allow_copy_paste ? 2 : 0) + (opts.panel_index > 0u ? 1 : 0);
  const float right_w = right_btns > 0 ? (static_cast<float>(right_btns) * btn_sz +
                                          static_cast<float>(right_btns - 1) * kBtnSp + kPad * 2.0f)
                                       : kPad;
  const float focus_w = std::max(48.0f, panel_w - right_w);

  const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
  const ImVec2 hdr_max(hdr_min.x + panel_w, hdr_min.y + hdr_h);
  ImDrawList *dl = ImGui::GetWindowDrawList();

  const ImVec4 hdr_bg = opts.is_container_active
                            ? SemanticColors::FieldTint(SemanticColors::INFO, 0.24f)
                            : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImU32 hdr_border = opts.is_container_active
                               ? ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText())
                               : ImGui::GetColorU32(ImGuiCol_Border);
  const float card_rounding = activeSlotRounding(3.0f);
  dl->AddRectFilled(hdr_min, hdr_max, ImGui::ColorConvertFloat4ToU32(hdr_bg),
                    card_rounding, ImDrawFlags_RoundCornersTop);
  dl->AddRect(hdr_min, hdr_max, hdr_border, card_rounding,
              opts.is_container_active ? 1.5f : 1.0f,
              ImDrawFlags_RoundCornersTop);

  ImGui::SetCursorScreenPos(hdr_min);
  if (ImGui::InvisibleButton("##FocusHeader", ImVec2(focus_w, hdr_h))) {
    action = {.kind = ContainerGridActionKind::FocusContainer, .panel_index = opts.panel_index};
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride) && !opts.is_container_active) {
    ImVec4 hov = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    hov.w = 0.25f;
    dl->AddRectFilled(hdr_min, ImVec2(hdr_min.x + focus_w, hdr_max.y),
                      ImGui::ColorConvertFloat4ToU32(hov), card_rounding,
                      ImDrawFlags_RoundCornersTopLeft);
  }
  Utils::SetTooltipOnHover("Click to inspect this container's properties",
                           ImGuiHoveredFlags_DelayNormal);

  if (opts.allow_drag_drop && ImGui::BeginDragDropTarget()) {
    if (const auto *drag = Utils::acceptTypedPayload<ContainerDragPayload>(
            resolveDragPayloadType(opts.dockable_mode))) {
      if (drag->open_panel_index != opts.panel_index) {
        action = {.kind = ContainerGridActionKind::MoveSlot,
                  .panel_index = opts.panel_index,
                  .slot_index = static_cast<uint32_t>(used),
                  .src_panel_index = drag->open_panel_index,
                  .src_slot_index = drag->slot_index};
      }
    }
    ImGui::EndDragDropTarget();
  }

  drawHeaderTitleAndStats(dl, hdr_min, hdr_max, focus_w, container, type, used, capacity, ctx, opts);

  if (right_btns > 0) {
    ImGui::SetCursorScreenPos(ImVec2(hdr_max.x - right_w + kPad, hdr_min.y + kPad));
    bool first = true;
    auto nextBtn = [&]() {
      if (!first) ImGui::SameLine(0.0f, kBtnSp);
      first = false;
    };
    if (opts.allow_copy_paste) {
      nextBtn();
      if (Utils::RenderSquareIconButton("CopyCont", ICON_FA_COPY,
                                        used == 0u ? "Container is empty" : "Copy contents",
                                        false, used == 0u)) {
        action = {.kind = ContainerGridActionKind::CopyContents, .panel_index = opts.panel_index};
      }
      nextBtn();
      const bool full = (used >= capacity);
      const char *tip = !opts.has_clipboard_contents ? "Clipboard has no container contents"
                        : full                       ? "Container is full"
                                                     : "Paste contents";
      if (Utils::RenderSquareIconButton("PasteCont", ICON_FA_PASTE, tip, false,
                                        !opts.has_clipboard_contents || full)) {
        action = {.kind = ContainerGridActionKind::PasteContents, .panel_index = opts.panel_index};
      }
    }
    if (opts.panel_index > 0u) {
      nextBtn();
      if (Utils::RenderSquareIconButton("CloseCont", ICON_FA_XMARK, "Close nested container")) {
        action = {.kind = ContainerGridActionKind::CloseContainerPanel, .panel_index = opts.panel_index};
      }
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(hdr_min.x, hdr_max.y));
  return action;
}

void renderSlotCell(ImDrawList *dl, size_t slot_idx, ImVec2 s_min, float slot_sz,
                    const Domain::Item *slot_item, size_t used, uint16_t capacity,
                    const Domain::ItemDefinitionStore *store, const ContainerGridContext &ctx,
                    const ContainerGridOptions &opts, const SlotChromeColors &slot_colors,
                    bool &any_slot_hovered, ContainerGridAction &action) {
  const ImVec2 s_max(s_min.x + slot_sz, s_min.y + slot_sz);
  const Domain::ItemType *slot_type = slot_item ? resolveType(*slot_item, ctx) : nullptr;
  const bool is_child_cont =
      slot_item && Services::Properties::ContainerEditSession::isItemContainer(*slot_item, store);
  const bool is_active = opts.active_slot_index.has_value() && *opts.active_slot_index == slot_idx;
  auto setAct = [&](ContainerGridActionKind kind) {
    action = {.kind = kind, .panel_index = opts.panel_index, .slot_index = static_cast<uint32_t>(slot_idx)};
  };

  ImGui::PushID(static_cast<int>(slot_idx));
  ImGui::SetCursorScreenPos(s_min);
  const bool clicked = ImGui::InvisibleButton("##Slot", ImVec2(slot_sz, slot_sz));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  any_slot_hovered |= hovered;

  drawSpriteSlotChrome(dl, s_min, s_max,
                       {.selected = is_active,
                        .hovered = hovered,
                        .rounding = opts.use_large_icons ? 3.0f : 2.0f,
                        .empty = (slot_item == nullptr)},
                       &slot_colors);

  if (slot_item) {
    renderItemSlotIcon(dl, *slot_item, slot_type,
                       ImVec2(s_min.x + kSlotPad, s_min.y + kSlotPad),
                       ImVec2(s_max.x - kSlotPad, s_max.y - kSlotPad),
                       makeIconContext(ctx));
    if (slot_type && slot_type->isStackable() && slot_item->getCount() > 1u) {
      drawStackCountBadge(dl, s_min, s_max, slot_item->getCount());
    }
    if (is_child_cont) drawNestedContainerCornerMark(dl, s_max, s_min.y, opts.use_large_icons);
  }

  if (hovered) {
    if (slot_item) {
      std::array<char, 48> name_buf{};
      const std::string_view item_name = formatItemNameToStack(name_buf, *slot_item, slot_type);
      const bool show_count = slot_type && slot_type->isStackable() && slot_item->getCount() > 1u;
      std::array<char, 256> tip_buf{};
      const std::string_view tip =
          show_count
              ? MapEditor::Utils::formatToStack(
                    tip_buf, "{} (ID: {}) x{}{}", item_name,
                    slot_item->getServerId(), slot_item->getCount(),
                    is_child_cont ? "\nClick to open nested container" : "")
              : MapEditor::Utils::formatToStack(
                    tip_buf, "{} (ID: {}){}", item_name,
                    slot_item->getServerId(),
                    is_child_cont ? "\nClick to open nested container" : "");
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(tip.data(), tip.data() + tip.size());
      ImGui::EndTooltip();
    } else {
      Utils::SetTooltipOnHover("Empty Slot - Click to add item");
    }
  }

  if (clicked && !action.hasAction()) {
    if (slot_item) {
      setAct(is_child_cont ? ContainerGridActionKind::OpenContainerSlot
                           : (opts.dockable_mode ? ContainerGridActionKind::EditSlot
                                                 : ContainerGridActionKind::SelectSlot));
    } else if (opts.allow_add_remove) {
      setAct(ContainerGridActionKind::AddAtSlot);
    }
  }

  if (ImGui::BeginPopupContextItem("##SlotCtx")) {
    if (slot_item) {
      if (ImGui::MenuItem(ICON_FA_PEN " Edit Item")) setAct(ContainerGridActionKind::EditSlot);
      if (is_child_cont && ImGui::MenuItem(ICON_FA_FOLDER_OPEN " Open Container")) {
        setAct(ContainerGridActionKind::OpenContainerSlot);
      }
      ImGui::Separator();
    }
    if (ImGui::MenuItem(ICON_FA_PLUS " Add Item", nullptr, false, opts.allow_add_remove && used < capacity)) {
      setAct(ContainerGridActionKind::AddAtSlot);
    }
    if (slot_item && ImGui::MenuItem(ICON_FA_TRASH " Remove Item", nullptr, false, opts.allow_add_remove)) {
      setAct(ContainerGridActionKind::RemoveSlot);
    }
    ImGui::EndPopup();
  }

  if (opts.allow_drag_drop && slot_item &&
      ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
    const ContainerDragPayload payload{opts.panel_index, static_cast<uint32_t>(slot_idx)};
    ImGui::SetDragDropPayload(resolveDragPayloadType(opts.dockable_mode), &payload, sizeof(payload));
    std::array<char, 48> name_buf{};
    std::array<char, 160> drag_buf{};
    const std::string_view drag_lbl = MapEditor::Utils::formatToStack(
        drag_buf, "{} (#{})", formatItemNameToStack(name_buf, *slot_item, slot_type),
        slot_item->getServerId());
    ImGui::TextUnformatted(drag_lbl.data(), drag_lbl.data() + drag_lbl.size());
    ImGui::EndDragDropSource();
  }
  if (opts.allow_drag_drop && ImGui::BeginDragDropTarget()) {
    if (const auto *drag = Utils::acceptTypedPayload<ContainerDragPayload>(
            resolveDragPayloadType(opts.dockable_mode))) {
      if (!(drag->open_panel_index == opts.panel_index && drag->slot_index == static_cast<uint32_t>(slot_idx))) {
        const bool drop_into = (slot_item && is_child_cont);
        action = {.kind = drop_into ? ContainerGridActionKind::DropIntoContainerSlot
                                    : ContainerGridActionKind::MoveSlot,
                  .panel_index = opts.panel_index,
                  .slot_index = drop_into ? static_cast<uint32_t>(slot_idx)
                                          : static_cast<uint32_t>(std::min<size_t>(slot_idx, used)),
                  .src_panel_index = drag->open_panel_index,
                  .src_slot_index = drag->slot_index};
      }
    }
    ImGui::EndDragDropTarget();
  }
  ImGui::PopID();
}

} // namespace

ContainerGridAction renderContainerGrid(const Domain::Item &container,
                                        const ContainerGridContext &ctx,
                                        const ContainerGridOptions &opts) {
  ContainerGridAction action{};
  ImGui::PushID(opts.id_scope ? opts.id_scope : "ContainerGrid");
  ImGui::PushID(static_cast<int>(opts.panel_index));

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(ctx.sprite_manager->getGeneration());
  }

  const Domain::ItemDefinitionStore *store =
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;
  const Domain::ItemType *cont_type = resolveType(container, ctx);
  const auto &children = container.getContainerItems();
  const size_t used = children.size();
  const uint16_t raw_cap =
      (opts.capacity_override > 0u)
          ? opts.capacity_override
          : Services::Properties::ContainerEditSession::resolveContainerCapacity(container, store);
  const uint16_t capacity = static_cast<uint16_t>(std::max<size_t>(raw_cap, used));

  const float panel_w = std::max(140.0f, ImGui::GetContentRegionAvail().x);
  if (opts.show_header) {
    action = renderContainerHeader(container, cont_type, used, capacity, panel_w, ctx, opts);
  }

  const float slot_sz = (opts.use_large_icons ? 32.0f : 16.0f) + kSlotPad * 2.0f;
  const int target_cols = opts.use_large_icons ? 6 : 12;
  const int cols = std::clamp(
      static_cast<int>((std::max(slot_sz, panel_w - kGridPad * 2.0f) + kSlotSpacing) / (slot_sz + kSlotSpacing)),
      1, target_cols);
  const size_t total_slots = static_cast<size_t>(capacity);
  const size_t rows = total_slots > 0u ? ((total_slots + static_cast<size_t>(cols) - 1u) / static_cast<size_t>(cols)) : 1u;
  const float grid_h = kGridPad * 2.0f + static_cast<float>(rows) * slot_sz +
                       static_cast<float>(rows > 0u ? rows - 1u : 0u) * kSlotSpacing;

  const ImVec2 grid_min = ImGui::GetCursorScreenPos();
  const ImVec2 grid_max(grid_min.x + panel_w, grid_min.y + grid_h);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float card_rounding = activeSlotRounding(3.0f);
  const ImDrawFlags round_flags = opts.show_header ? ImDrawFlags_RoundCornersBottom : ImDrawFlags_RoundCornersAll;
  dl->AddRectFilled(grid_min, grid_max, ImGui::GetColorU32(ImGuiCol_ChildBg), card_rounding, round_flags);
  dl->AddRect(grid_min, grid_max, ImGui::GetColorU32(ImGuiCol_Border), card_rounding, 1.0f, round_flags);

  const SlotChromeColors slot_colors = resolveSlotChromeColors();
  bool any_slot_hovered = false;
  ImGui::BeginGroup();
  if (total_slots == 0u) {
    ImGui::SetCursorScreenPos(ImVec2(grid_min.x + kGridPad, grid_min.y + kGridPad));
    Typography::ScopedFont small_f(Typography::Role::Small);
    ImGui::TextColored(SemanticColors::MutedText(), "No container slots");
  } else {
    for (size_t i = 0; i < total_slots; ++i) {
      const ImVec2 s_min(
          grid_min.x + kGridPad + static_cast<float>(i % static_cast<size_t>(cols)) * (slot_sz + kSlotSpacing),
          grid_min.y + kGridPad + static_cast<float>(i / static_cast<size_t>(cols)) * (slot_sz + kSlotSpacing));
      const Domain::Item *slot_item = (i < used) ? children[i].get() : nullptr;
      renderSlotCell(dl, i, s_min, slot_sz, slot_item, used, capacity, store, ctx, opts, slot_colors, any_slot_hovered, action);
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(grid_min.x, grid_max.y));
  ImGui::Dummy(ImVec2(panel_w, 0.0f));
  ImGui::EndGroup();

  if (opts.allow_drag_drop && !any_slot_hovered && !action.hasAction() && ImGui::BeginDragDropTarget()) {
    if (const auto *drag = Utils::acceptTypedPayload<ContainerDragPayload>(
            resolveDragPayloadType(opts.dockable_mode))) {
      action = {.kind = ContainerGridActionKind::MoveSlot,
                .panel_index = opts.panel_index,
                .slot_index = static_cast<uint32_t>(used),
                .src_panel_index = drag->open_panel_index,
                .src_slot_index = drag->slot_index};
    }
    ImGui::EndDragDropTarget();
  }

  ImGui::PopID();
  ImGui::PopID();
  return action;
}

} // namespace MapEditor::UI::Properties
