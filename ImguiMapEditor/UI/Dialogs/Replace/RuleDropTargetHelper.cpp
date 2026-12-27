#include "UI/Dialogs/Replace/RuleDropTargetHelper.h"

#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <imgui_internal.h>
#include <optional>
#include <string_view>
#include <vector>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Services::Replace::CellColumn;
using Services::Replace::DropZone;

constexpr ImGuiDragDropFlags kNoDefaultRectFlags =
    ImGuiDragDropFlags_AcceptNoDrawDefaultRect;

[[nodiscard]] bool acceptItemPayload(DropZone zone, size_t row,
                                     std::optional<size_t> replace_target_idx,
                                     ReplaceActionList &actions_out) {
  const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(
      kReplaceItemDragPayloadType, kNoDefaultRectFlags);
  if (!payload ||
      payload->DataSize != static_cast<int>(sizeof(ReplaceItemDragPayload))) {
    return false;
  }
  ReplaceItemDragPayload data{};
  std::memcpy(&data, payload->Data, sizeof(data));
  const auto span = data.span();
  if (span.empty()) {
    return false;
  }
  actions_out.push_back(DropItemsOnRuleAction{
      .zone = zone,
      .row = row,
      .replace_target_index = replace_target_idx,
      .item_ids = std::vector<uint16_t>(span.begin(), span.end()),
  });
  return true;
}

[[nodiscard]] bool acceptRuleCellPayload(
    DropZone zone, size_t to_row, std::optional<size_t> replace_target_idx,
    CellColumn required_column, ReplaceActionList &actions_out) {
  const ImGuiPayload *peek = ImGui::GetDragDropPayload();
  if (!peek || !peek->IsDataType(kReplaceRuleCellDragPayloadType) ||
      peek->DataSize != static_cast<int>(sizeof(ReplaceRuleCellDragPayload))) {
    return false;
  }
  ReplaceRuleCellDragPayload preview{};
  std::memcpy(&preview, peek->Data, sizeof(preview));
  if (preview.from_column != required_column) {
    return false;
  }
  const ImGuiPayload *accepted = ImGui::AcceptDragDropPayload(
      kReplaceRuleCellDragPayloadType, kNoDefaultRectFlags);
  if (!accepted) {
    return false;
  }
  ReplaceRuleCellDragPayload moved{};
  std::memcpy(&moved, accepted->Data, sizeof(moved));
  actions_out.push_back(MoveRuleCellAction{
      .from_row = moved.from_row,
      .from_column = moved.from_column,
      .from_index = moved.from_index,
      .to_zone = zone,
      .to_row = to_row,
      .replace_target_index = replace_target_idx,
  });
  return true;
}

void drawColumnHoverBanner(ImDrawList *dl, ImVec2 rect_min, ImVec2 rect_max,
                           std::string_view text) {
  if (!dl || text.empty()) {
    return;
  }
  const ImVec2 r_min(std::floor(rect_min.x), std::floor(rect_min.y));
  const ImVec2 r_max(std::floor(rect_max.x), std::floor(rect_max.y));
  if (r_max.x <= r_min.x + 4.0f || r_max.y <= r_min.y + 4.0f) {
    return;
  }

  ImVec4 tint = SC::BadgeBg(SC::INFO);
  tint.w = SC::IsLightTheme() ? 0.30f : 0.24f;
  dl->AddRectFilled(r_min, r_max, ImGui::ColorConvertFloat4ToU32(tint), 4.0f);
  dl->AddRect(r_min, r_max, ImGui::ColorConvertFloat4ToU32(SC::InfoText()),
              4.0f, 0, 2.0f);

  Typography::ScopedFont small_bold(Typography::Role::Small,
                                    Typography::Weight::Bold);
  const ImVec2 tsz = ImGui::CalcTextSize(text.data(), text.data() + text.size());
  const float avail_w = std::max(16.0f, (r_max.x - r_min.x) - 8.0f);
  const float pill_w = std::min(avail_w, std::ceil(tsz.x + 14.0f));
  const float pill_h = std::ceil(tsz.y + 6.0f);
  const float px = std::floor(r_min.x + ((r_max.x - r_min.x) - pill_w) * 0.5f);
  const float py = std::floor(r_min.y + ((r_max.y - r_min.y) - pill_h) * 0.5f);
  const ImVec2 p_min(px, std::max(r_min.y + 2.0f, py));
  const ImVec2 p_max(p_min.x + pill_w,
                     std::min(r_max.y - 2.0f, p_min.y + pill_h));

  const ImVec4 pill_bg = SC::INFO;
  const ImU32 pill_fg = ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(pill_bg));
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(pill_bg), 3.0f);
  dl->PushClipRect(ImVec2(p_min.x + 3.0f, p_min.y),
                   ImVec2(p_max.x - 3.0f, p_max.y), true);
  dl->AddText(ImVec2(std::floor(p_min.x + (pill_w - tsz.x) * 0.5f),
                     std::floor(p_min.y + ((p_max.y - p_min.y) - tsz.y) * 0.5f)),
              pill_fg, text.data(), text.data() + text.size());
  dl->PopClipRect();
}

} // namespace

ActiveRuleDragInfo peekActiveRuleDrag() noexcept {
  ActiveRuleDragInfo info{};
  const ImGuiPayload *payload = ImGui::GetDragDropPayload();
  if (!payload) {
    return info;
  }
  if (payload->IsDataType(kReplaceItemDragPayloadType) &&
      payload->DataSize == static_cast<int>(sizeof(ReplaceItemDragPayload))) {
    ReplaceItemDragPayload data{};
    std::memcpy(&data, payload->Data, sizeof(data));
    const size_t n = data.span().size();
    info.is_item_drag = (n > 0u);
    info.item_count = n;
  } else if (payload->IsDataType(kReplaceRuleCellDragPayloadType) &&
             payload->DataSize ==
                 static_cast<int>(sizeof(ReplaceRuleCellDragPayload))) {
    ReplaceRuleCellDragPayload data{};
    std::memcpy(&data, payload->Data, sizeof(data));
    info.is_rule_cell_drag = true;
    info.cell_column = data.from_column;
    info.cell_item_id = data.item_id;
  }
  return info;
}

void emitRuleCellDragSource(size_t row, CellColumn col, size_t idx,
                            uint16_t item_id,
                            const ReplaceDialogRenderContext &ctx,
                            const PaletteSlotColors &slot_colors,
                            int64_t anim_ms) {
  if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
    return;
  }
  const ReplaceRuleCellDragPayload drag{row, col, idx, item_id};
  ImGui::SetDragDropPayload(kReplaceRuleCellDragPayloadType, &drag,
                            sizeof(drag));
  renderSingleItemDragPreview(
      item_id, col == CellColumn::Source ? "Move source" : "Move target", ctx,
      slot_colors, anim_ms);
  ImGui::EndDragDropSource();
}

bool acceptTargetCellSwapDrop(size_t row, size_t target_idx,
                              bool &hovering_swap_out,
                              ReplaceActionList &actions_out) {
  hovering_swap_out = false;
  const ActiveRuleDragInfo drag = peekActiveRuleDrag();
  const bool single_item = drag.is_item_drag && drag.item_count == 1u;
  const bool target_cell =
      drag.is_rule_cell_drag && drag.cell_column == CellColumn::Target;
  if (!single_item && !target_cell) {
    return false;
  }
  if (!ImGui::BeginDragDropTarget()) {
    return false;
  }
  hovering_swap_out = true;
  bool accepted = false;
  if (single_item) {
    accepted = acceptItemPayload(DropZone::Target, row, target_idx, actions_out);
  } else if (target_cell) {
    accepted = acceptRuleCellPayload(DropZone::Target, row, target_idx,
                                     CellColumn::Target, actions_out);
  }
  ImGui::EndDragDropTarget();
  return accepted;
}

void drawTargetSwapHoverOverlay(ImDrawList *dl, ImVec2 cell_min,
                                ImVec2 cell_max) {
  if (!dl) {
    return;
  }
  drawContainedStroke(dl, std::floor(cell_min.x), std::floor(cell_min.y),
                      std::floor(cell_max.x), std::floor(cell_max.y),
                      ImGui::ColorConvertFloat4ToU32(SC::InfoText()),
                      activeSlotRounding(3.0f), 2.0f);

  Typography::ScopedFont small_bold(Typography::Role::Small,
                                    Typography::Weight::Bold);
  constexpr std::string_view kLabel = "Replace";
  const ImVec2 tsz =
      ImGui::CalcTextSize(kLabel.data(), kLabel.data() + kLabel.size());
  const float cell_w = cell_max.x - cell_min.x;
  const float pill_w =
      std::min(std::max(12.0f, cell_w - 2.0f), std::ceil(tsz.x + 8.0f));
  const float pill_h = std::ceil(tsz.y + 2.0f);
  const float px = std::floor(cell_min.x + (cell_w - pill_w) * 0.5f);
  const float py = std::max(std::floor(cell_min.y + 1.0f),
                            std::floor(cell_max.y - pill_h - 2.0f));
  const ImVec2 p_min(px, py);
  const ImVec2 p_max(px + pill_w, std::min(cell_max.y - 1.0f, py + pill_h));

  const ImVec4 bg = SC::INFO;
  const ImU32 fg = ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(bg));
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->PushClipRect(ImVec2(p_min.x + 1.0f, p_min.y),
                   ImVec2(p_max.x - 1.0f, p_max.y), true);
  dl->AddText(ImVec2(std::floor(p_min.x + (pill_w - tsz.x) * 0.5f),
                     std::floor(p_min.y + ((p_max.y - p_min.y) - tsz.y) * 0.5f)),
              fg, kLabel.data(), kLabel.data() + kLabel.size());
  dl->PopClipRect();
}

void renderRuleAddDropSlot(DropZone zone, bool remove_mode, float icon_sz,
                           const PaletteSlotColors &slot_colors) {
  const float slot_sz = paletteGridCellWidth(icon_sz);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 s_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 s_max(s_min.x + slot_sz, s_min.y + slot_sz);

  ImGui::InvisibleButton(zone == DropZone::Source ? "##add_src" : "##add_tgt",
                         ImVec2(slot_sz, slot_sz));
  const bool hovered = ImGui::IsItemHovered();
  const bool accepts_drop = !(zone == DropZone::Target && remove_mode);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawSpriteSlotChrome(dl, s_min, s_max,
                       {.selected = false,
                        .hovered = hovered && accepts_drop,
                        .empty = true},
                       &slot_colors);
  const char *glyph =
      (zone == DropZone::Target && remove_mode) ? ICON_FA_TRASH : ICON_FA_PLUS;
  const ImVec4 fg = (zone == DropZone::Target && remove_mode)
                        ? SC::DangerText()
                        : SC::MutedText();
  const ImVec2 tsz = ImGui::CalcTextSize(glyph);
  dl->AddText(ImVec2(std::floor(s_min.x + (slot_sz - tsz.x) * 0.5f),
                     std::floor(s_min.y + (slot_sz - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(fg), glyph);

  if (hovered) {
    Utils::SetTooltipOnHover(
        zone == DropZone::Source
            ? "Drop item(s) anywhere in IF FOUND to add sources"
            : (remove_mode
                   ? "Row is in Remove mode - toggle the trash button to add targets"
                   : "Drop item(s) anywhere in THEN to add replacement targets"));
  }
}

bool handleRuleColumnDropTarget(ImGuiID target_id, ImVec2 rect_min,
                                ImVec2 rect_max, size_t row, DropZone zone,
                                bool accepts_drop,
                                ReplaceActionList &actions_out) {
  if (!accepts_drop) {
    return false;
  }
  const ActiveRuleDragInfo drag = peekActiveRuleDrag();
  const CellColumn required_col =
      (zone == DropZone::Source) ? CellColumn::Source : CellColumn::Target;
  const bool compatible =
      drag.is_item_drag ||
      (drag.is_rule_cell_drag && drag.cell_column == required_col);
  if (!compatible) {
    return false;
  }
  if (!ImGui::BeginDragDropTargetCustom(ImRect(rect_min, rect_max), target_id)) {
    return false;
  }

  std::array<char, 64> banner{};
  if (drag.is_item_drag) {
    const auto res = std::format_to_n(
        banner.data(), banner.size() - 1u, "+ Add {} {} to Rule #{}",
        drag.item_count, drag.item_count == 1u ? "item" : "items", row + 1u);
    *res.out = '\0';
    static_cast<void>(acceptItemPayload(zone, row, std::nullopt, actions_out));
  } else {
    const auto res = std::format_to_n(
        banner.data(), banner.size() - 1u, "Move {} to Rule #{}",
        required_col == CellColumn::Source ? "source" : "target", row + 1u);
    *res.out = '\0';
    static_cast<void>(acceptRuleCellPayload(zone, row, std::nullopt,
                                            required_col, actions_out));
  }
  drawColumnHoverBanner(ImGui::GetWindowDrawList(), rect_min, rect_max,
                        banner.data());
  ImGui::EndDragDropTarget();
  return true;
}

void registerRuleColumnDropZone(const char *id, ImVec2 col_min, float col_w,
                                float cell_w, float bottom_y, size_t row,
                                DropZone zone, bool accepts_drop,
                                ReplaceActionList &actions_out) {
  const ImVec2 r_min(col_min.x - 2.0f, col_min.y - 2.0f);
  const ImVec2 r_max(col_min.x + col_w + 2.0f,
                     std::max(col_min.y + cell_w + 2.0f, bottom_y));
  static_cast<void>(handleRuleColumnDropTarget(ImGui::GetID(id), r_min, r_max,
                                               row, zone, accepts_drop,
                                               actions_out));
}

void renderNewRuleDropZoneBanner(bool empty_rules,
                                 ReplaceActionList &actions_out) {
  float small_lh = 0.0f;
  {
    Typography::ScopedFont small_probe(Typography::Role::Small);
    small_lh = ImGui::GetTextLineHeight();
  }
  const float zone_h =
      empty_rules ? std::max(58.0f, std::ceil(small_lh * 2.0f + 24.0f))
                  : std::max(44.0f, std::ceil(small_lh + 22.0f));
  const float w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 z_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 z_max(z_min.x + w, z_min.y + zone_h);

  ImGui::InvisibleButton("##new_rule_drop_zone", ImVec2(w, zone_h));
  const ActiveRuleDragInfo drag = peekActiveRuleDrag();
  const bool compatible =
      drag.is_item_drag ||
      (drag.is_rule_cell_drag && drag.cell_column == CellColumn::Source);
  bool drop_hovered = false;
  if (compatible && ImGui::BeginDragDropTarget()) {
    drop_hovered = true;
    if (drag.is_item_drag) {
      static_cast<void>(
          acceptItemPayload(DropZone::NewRule, 0u, std::nullopt, actions_out));
    } else {
      static_cast<void>(acceptRuleCellPayload(DropZone::NewRule, 0u,
                                              std::nullopt, CellColumn::Source,
                                              actions_out));
    }
    ImGui::EndDragDropTarget();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(
      z_min, z_max,
      ImGui::ColorConvertFloat4ToU32(
          drop_hovered ? SC::BadgeBg(SC::INFO) : SC::FieldTint(SC::MUTED, 0.08f)),
      4.0f);
  dl->AddRect(z_min, z_max,
              drop_hovered ? ImGui::ColorConvertFloat4ToU32(SC::InfoText())
                           : ImGui::GetColorU32(ImGuiCol_Border),
              4.0f, 0, drop_hovered ? 2.0f : 1.0f);

  std::array<char, 80> label_buf{};
  std::string_view msg;
  if (drop_hovered && drag.is_item_drag) {
    const auto res = std::format_to_n(
        label_buf.data(), label_buf.size() - 1u, "+ Create {} new {}",
        drag.item_count, drag.item_count == 1u ? "rule" : "rules");
    *res.out = '\0';
    msg = std::string_view(label_buf.data(),
                           static_cast<size_t>(res.out - label_buf.data()));
  } else if (drop_hovered && drag.is_rule_cell_drag) {
    msg = "+ Move source to new rule";
  } else {
    msg = empty_rules ? "Drop a tile here to create your first rule"
                      : "Drop a tile here to add another rule";
  }

  const float max_text_w = std::max(40.0f, w - 16.0f);
  dl->PushClipRect(ImVec2(z_min.x + 6.0f, z_min.y + 4.0f),
                   ImVec2(z_max.x - 6.0f, z_max.y - 4.0f), true);
  {
    Typography::ScopedFont font(Typography::Role::Small,
                                drop_hovered ? Typography::Weight::Bold
                                             : Typography::Weight::Regular);
    std::array<char, 128> primary_buf{};
    const std::string_view primary =
        ellipsizeUtf8Line(msg, max_text_w, primary_buf.data(),
                          primary_buf.size());
    const ImVec2 tsz =
        ImGui::CalcTextSize(primary.data(), primary.data() + primary.size());

    if (empty_rules && !drop_hovered) {
      constexpr std::string_view kOnboardingHint =
          "Drag items or brushes here - Ctrl/Shift multi-select, Ctrl+D duplicate";
      constexpr float kLineGap = 4.0f;
      std::array<char, 128> hint_buf{};
      const std::string_view hint = ellipsizeUtf8Line(
          kOnboardingHint, max_text_w, hint_buf.data(), hint_buf.size());
      const ImVec2 hsz =
          ImGui::CalcTextSize(hint.data(), hint.data() + hint.size());
      const float block_h = tsz.y + kLineGap + hsz.y;
      const float start_y = std::floor(z_min.y + (zone_h - block_h) * 0.5f);
      dl->AddText(ImVec2(std::floor(z_min.x + (w - tsz.x) * 0.5f), start_y),
                  ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()),
                  primary.data(), primary.data() + primary.size());
      dl->AddText(ImVec2(std::floor(z_min.x + (w - hsz.x) * 0.5f),
                         std::floor(start_y + tsz.y + kLineGap)),
                  ImGui::ColorConvertFloat4ToU32(SC::BadgeMutedText()),
                  hint.data(), hint.data() + hint.size());
    } else {
      dl->AddText(ImVec2(std::floor(z_min.x + (w - tsz.x) * 0.5f),
                         std::floor(z_min.y + (zone_h - tsz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(drop_hovered
                                                     ? SC::InfoText()
                                                     : SC::BadgeMutedText()),
                  primary.data(), primary.data() + primary.size());
    }
  }
  dl->PopClipRect();
}

} // namespace MapEditor::UI::Dialogs
