#include "UI/Widgets/Properties/ContainerGridWidget.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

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

[[nodiscard]] std::string formatItemName(const Domain::Item &item, const Domain::ItemType *type) {
  return (type && !type->name.empty()) ? type->name : std::format("Item #{}", item.getServerId());
}

void drawItemIconInRect(ImDrawList *dl, const Domain::Item &item, const Domain::ItemType *type,
                        ImVec2 icon_min, ImVec2 icon_max, const ContainerGridContext &ctx) {
  const auto indicator = Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, indicator, icon_min, icon_max);
    return;
  }
  if (ctx.sprite_manager && type) {
    const bool uses_sub = type->isFluidContainer() || type->isSplash() || type->isStackable();
    const std::optional<uint16_t> sub = uses_sub ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
    if (const auto *tex = Utils::GetItemPreview(*ctx.sprite_manager, type, sub, 0);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          icon_min, icon_max, static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
                   ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
                   ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
      return;
    }
  }
  const ImVec2 sz = ImGui::CalcTextSize(ICON_FA_CUBE);
  dl->AddText(ImVec2(std::floor(icon_min.x + (icon_max.x - icon_min.x - sz.x) * 0.5f),
                     std::floor(icon_min.y + (icon_max.y - icon_min.y - sz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()), ICON_FA_CUBE);
}

void drawStackCountBadge(ImDrawList *dl, ImVec2 slot_min, ImVec2 slot_max, uint16_t count) {
  Typography::ScopedFont small_f(Typography::Role::Small);
  std::array<char, 16> buf{};
  const size_t len = static_cast<size_t>(std::format_to_n(buf.data(), buf.size() - 1, "{}", count).out - buf.data());
  buf[len] = '\0';

  const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), buf.data() + len);
  const ImVec2 p_max(slot_max.x - 1.0f, slot_max.y - 1.0f);
  const ImVec2 p_min(std::max(slot_min.x + 1.0f, p_max.x - tsz.x - 4.0f),
                     std::max(slot_min.y + 1.0f, p_max.y - tsz.y - 1.0f));
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
  bg.w = 0.82f;
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->AddText(ImVec2(std::floor(p_min.x + 2.0f), std::floor(p_min.y)),
              ImGui::ColorConvertFloat4ToU32(SemanticColors::TextPrimary()), buf.data(), buf.data() + len);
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
  drawItemIconInRect(dl, container, type, ImVec2(ix, iy), ImVec2(ix + kMiniIcon, iy + kMiniIcon), ctx);

  float cx = ix + kMiniIcon + 6.0f;
  {
    Typography::ScopedFont f(Typography::Role::Body,
                             opts.is_container_active ? Typography::Weight::Bold : Typography::Weight::Regular);
    const std::string name = formatItemName(container, type);
    const ImVec2 nsz = ImGui::CalcTextSize(name.c_str());
    dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - nsz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SemanticColors::HeaderText()), name.c_str());
    cx += nsz.x + 6.0f;
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    if (opts.parent_slot_index.has_value()) {
      const std::string tag = std::format("[Slot {}]", *opts.parent_slot_index + 1u);
      const ImVec2 tsz = ImGui::CalcTextSize(tag.c_str());
      dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - tsz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()), tag.c_str());
      cx += tsz.x + 6.0f;
    }
    const std::string cap = std::format("{}/{}", used, capacity);
    const ImVec2 csz = ImGui::CalcTextSize(cap.c_str());
    const ImVec4 col = (used >= capacity && capacity > 0u) ? SemanticColors::WarningText() : SemanticColors::MutedText();
    dl->AddText(ImVec2(cx, std::floor(hdr_min.y + (hdr_h - csz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(col), cap.c_str());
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
  dl->AddRectFilled(hdr_min, hdr_max, ImGui::ColorConvertFloat4ToU32(hdr_bg), 3.0f, ImDrawFlags_RoundCornersTop);
  dl->AddRect(hdr_min, hdr_max, hdr_border, 3.0f, opts.is_container_active ? 1.5f : 1.0f,
              ImDrawFlags_RoundCornersTop);

  ImGui::SetCursorScreenPos(hdr_min);
  if (ImGui::InvisibleButton("##FocusHeader", ImVec2(focus_w, hdr_h))) {
    action = {.kind = ContainerGridActionKind::FocusContainer, .panel_index = opts.panel_index};
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride) && !opts.is_container_active) {
    ImVec4 hov = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    hov.w = 0.25f;
    dl->AddRectFilled(hdr_min, ImVec2(hdr_min.x + focus_w, hdr_max.y),
                      ImGui::ColorConvertFloat4ToU32(hov), 3.0f, ImDrawFlags_RoundCornersTopLeft);
  }
  Utils::SetTooltipOnHover("Click to inspect this container's properties",
                           ImGuiHoveredFlags_DelayNormal);

  if (opts.allow_drag_drop && ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *p = ImGui::AcceptDragDropPayload(resolveDragPayloadType(opts.dockable_mode))) {
      const auto *drag = static_cast<const ContainerDragPayload *>(p->Data);
      if (drag && drag->open_panel_index != opts.panel_index) {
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
                    const ContainerGridOptions &opts, bool &any_slot_hovered,
                    ContainerGridAction &action) {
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

  const ImVec4 base_bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImVec4 slot_bg = is_active ? SemanticColors::FieldTint(SemanticColors::INFO, 0.28f)
                                   : (hovered ? ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered)
                                              : (slot_item ? base_bg
                                                           : ImVec4(base_bg.x, base_bg.y, base_bg.z, base_bg.w * 0.55f)));
  const ImU32 border = is_active ? ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText())
                                 : ImGui::GetColorU32(ImGuiCol_Border);
  dl->AddRectFilled(s_min, s_max, ImGui::ColorConvertFloat4ToU32(slot_bg), 2.0f);
  dl->AddRect(s_min, s_max, border, 2.0f, is_active ? 2.0f : 1.0f);

  if (slot_item) {
    drawItemIconInRect(dl, *slot_item, slot_type, ImVec2(s_min.x + kSlotPad, s_min.y + kSlotPad),
                       ImVec2(s_max.x - kSlotPad, s_max.y - kSlotPad), ctx);
    if (slot_type && slot_type->isStackable() && slot_item->getCount() > 1u) {
      drawStackCountBadge(dl, s_min, s_max, slot_item->getCount());
    }
    if (is_child_cont) drawNestedContainerCornerMark(dl, s_max, s_min.y, opts.use_large_icons);
  }

  if (hovered) {
    if (slot_item) {
      std::string tip = std::format("{} (ID: {})", formatItemName(*slot_item, slot_type), slot_item->getServerId());
      if (slot_type && slot_type->isStackable() && slot_item->getCount() > 1u) {
        tip += std::format(" x{}", slot_item->getCount());
      }
      if (is_child_cont) tip += "\nClick to open nested container";
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(tip.c_str());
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
    const std::string lbl = formatItemName(*slot_item, slot_type);
    ImGui::Text("%s (#%u)", lbl.c_str(), static_cast<unsigned>(slot_item->getServerId()));
    ImGui::EndDragDropSource();
  }
  if (opts.allow_drag_drop && ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *p = ImGui::AcceptDragDropPayload(resolveDragPayloadType(opts.dockable_mode))) {
      const auto *drag = static_cast<const ContainerDragPayload *>(p->Data);
      if (drag && !(drag->open_panel_index == opts.panel_index && drag->slot_index == static_cast<uint32_t>(slot_idx))) {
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
  const ImDrawFlags round_flags = opts.show_header ? ImDrawFlags_RoundCornersBottom : ImDrawFlags_RoundCornersAll;
  dl->AddRectFilled(grid_min, grid_max, ImGui::GetColorU32(ImGuiCol_ChildBg), 3.0f, round_flags);
  dl->AddRect(grid_min, grid_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f, 1.0f, round_flags);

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
      renderSlotCell(dl, i, s_min, slot_sz, slot_item, used, capacity, store, ctx, opts, any_slot_hovered, action);
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(grid_min.x, grid_max.y));
  ImGui::Dummy(ImVec2(panel_w, 0.0f));
  ImGui::EndGroup();

  if (opts.allow_drag_drop && !any_slot_hovered && !action.hasAction() && ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *p = ImGui::AcceptDragDropPayload(resolveDragPayloadType(opts.dockable_mode))) {
      const auto *drag = static_cast<const ContainerDragPayload *>(p->Data);
      if (drag) {
        action = {.kind = ContainerGridActionKind::MoveSlot,
                  .panel_index = opts.panel_index,
                  .slot_index = static_cast<uint32_t>(used),
                  .src_panel_index = drag->open_panel_index,
                  .src_slot_index = drag->slot_index};
      }
    }
    ImGui::EndDragDropTarget();
  }

  ImGui::PopID();
  ImGui::PopID();
  return action;
}

} // namespace MapEditor::UI::Properties
