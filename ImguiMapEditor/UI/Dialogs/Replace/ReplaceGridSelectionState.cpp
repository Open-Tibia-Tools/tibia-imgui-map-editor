#include "UI/Dialogs/Replace/ReplaceGridSelectionState.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <unordered_set>

namespace MapEditor::UI::Dialogs {
namespace {
namespace SC = SemanticColors;
} // namespace

void ReplaceGridSelectionState::reset() noexcept {
  selected_flags_.clear();
  selected_count_ = 0u;
  selection_anchor_ = -1;
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
  drag_started_this_press_ = false;
}

void ReplaceGridSelectionState::clear() noexcept {
  std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
  selected_count_ = 0u;
  selection_anchor_ = -1;
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
}

void ReplaceGridSelectionState::rebuildForItemCount(
    size_t count, std::span<const uint16_t> surviving_item_ids,
    std::span<const uint16_t> prev_selected_ids, uint16_t prev_anchor_id) {
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
  selection_anchor_ = -1;
  selected_count_ = 0u;
  selected_flags_.assign(count, 0u);

  if (prev_selected_ids.empty() || surviving_item_ids.size() != count) {
    return;
  }
  std::unordered_set<uint16_t> prev_set(prev_selected_ids.begin(),
                                        prev_selected_ids.end());
  for (size_t i = 0u; i < count; ++i) {
    if (prev_set.contains(surviving_item_ids[i])) {
      selected_flags_[i] = 1u;
      ++selected_count_;
      if (surviving_item_ids[i] == prev_anchor_id) {
        selection_anchor_ = static_cast<int>(i);
      }
    }
  }
}

void ReplaceGridSelectionState::selectOnly(int index) noexcept {
  if (index < 0 || static_cast<size_t>(index) >= selected_flags_.size()) {
    clear();
    return;
  }
  std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
  selected_flags_[static_cast<size_t>(index)] = 1u;
  selected_count_ = 1u;
}

void ReplaceGridSelectionState::setSelected(int index, bool on) noexcept {
  if (index < 0 || static_cast<size_t>(index) >= selected_flags_.size()) {
    return;
  }
  uint8_t &flag = selected_flags_[static_cast<size_t>(index)];
  const uint8_t target = on ? uint8_t{1u} : uint8_t{0u};
  if (flag == target) {
    return;
  }
  flag = target;
  if (on) {
    ++selected_count_;
  } else if (selected_count_ > 0u) {
    --selected_count_;
  }
}

void ReplaceGridSelectionState::selectRange(int from_idx, int to_idx,
                                            bool keep_existing) noexcept {
  if (selected_flags_.empty()) {
    return;
  }
  const int max_i = static_cast<int>(selected_flags_.size()) - 1;
  const int lo = std::clamp(std::min(from_idx, to_idx), 0, max_i);
  const int hi = std::clamp(std::max(from_idx, to_idx), 0, max_i);
  if (!keep_existing) {
    std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
    selected_count_ = 0u;
  }
  for (int i = lo; i <= hi; ++i) {
    setSelected(i, true);
  }
}

void ReplaceGridSelectionState::selectAll() noexcept {
  std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{1u});
  selected_count_ = selected_flags_.size();
  if (!selected_flags_.empty() && selection_anchor_ < 0) {
    selection_anchor_ = 0;
  }
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
}

bool ReplaceGridSelectionState::handleMouseDown(int index, bool key_ctrl,
                                                bool key_shift) noexcept {
  if (index < 0 || static_cast<size_t>(index) >= selected_flags_.size()) {
    return false;
  }
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
  drag_started_this_press_ = false;

  const bool already_selected = isSelected(static_cast<size_t>(index));
  if (key_shift) {
    if (selection_anchor_ >= 0 &&
        static_cast<size_t>(selection_anchor_) < selected_flags_.size()) {
      selectRange(selection_anchor_, index, key_ctrl);
    } else {
      if (!key_ctrl) {
        selectOnly(index);
      } else {
        setSelected(index, true);
      }
      selection_anchor_ = index;
    }
    return false;
  }

  if (key_ctrl) {
    if (already_selected) {
      pending_ctrl_deselect_ = index;
    } else {
      setSelected(index, true);
      selection_anchor_ = index;
    }
    return false;
  }

  if (already_selected && selected_count_ > 1u) {
    pending_single_collapse_ = index;
    return false;
  }

  selectOnly(index);
  selection_anchor_ = index;
  return true;
}

void ReplaceGridSelectionState::onDragStarted(int index) noexcept {
  drag_started_this_press_ = true;
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
  if (index >= 0 && static_cast<size_t>(index) < selected_flags_.size() &&
      !isSelected(static_cast<size_t>(index))) {
    selectOnly(index);
    selection_anchor_ = index;
  }
}

std::optional<int> ReplaceGridSelectionState::commitPendingMouseUpIfReleased(
    bool mouse_left_down) noexcept {
  if (mouse_left_down) {
    return std::nullopt;
  }
  std::optional<int> collapsed_idx;
  if (!drag_started_this_press_) {
    if (pending_single_collapse_.has_value()) {
      const int idx = *pending_single_collapse_;
      if (idx >= 0 && static_cast<size_t>(idx) < selected_flags_.size()) {
        selectOnly(idx);
        selection_anchor_ = idx;
        collapsed_idx = idx;
      }
    } else if (pending_ctrl_deselect_.has_value()) {
      const int idx = *pending_ctrl_deselect_;
      if (idx >= 0 && static_cast<size_t>(idx) < selected_flags_.size()) {
        setSelected(idx, false);
        selection_anchor_ = idx;
      }
    }
  }
  pending_single_collapse_.reset();
  pending_ctrl_deselect_.reset();
  drag_started_this_press_ = false;
  return collapsed_idx;
}

void ReplaceGridSelectionState::collectSelectedIds(
    std::span<const uint16_t> entry_item_ids, std::vector<uint16_t> &out,
    size_t max_count) const {
  out.clear();
  const size_t n = std::min(entry_item_ids.size(), selected_flags_.size());
  for (size_t k = 0u; k < n; ++k) {
    if (selected_flags_[k] != 0u && entry_item_ids[k] != 0u) {
      out.push_back(entry_item_ids[k]);
      if (max_count > 0u && out.size() >= max_count) {
        break;
      }
    }
  }
}

void ReplaceGridSelectionState::renderActionBar(
    std::span<const uint16_t> entry_item_ids,
    const GridActionContext &action_ctx, ReplaceActionList *actions_out) {
  const ImVec4 bar_bg = SC::BadgeBg(SC::INFO);
  const float btn_sz = ImGui::GetFrameHeight();
  const float bar_h = btn_sz + 6.0f;

  ImGui::PushStyleColor(ImGuiCol_ChildBg, bar_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 3.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 3.0f));
  if (ImGui::BeginChild("##GridMultiSelBar", ImVec2(0.0f, bar_h),
                        ImGuiChildFlags_Borders,
                        ImGuiWindowFlags_NoScrollbar |
                            ImGuiWindowFlags_NoScrollWithMouse)) {
    const float row_start_x = ImGui::GetCursorPosX();
    const float row_y = ImGui::GetCursorPosY();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    constexpr float kBtnGap = 4.0f;
    const float right_w =
        (actions_out ? (btn_sz + kBtnGap) : 0.0f) + btn_sz;
    const float text_max_w = std::max(0.0f, avail_w - right_w - 6.0f);

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      const float line_h = ImGui::GetTextLineHeight();
      std::array<char, 48> count_buf{};
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u,
                        "{} items selected", selected_count_)
           .out = '\0';
      if (ImGui::CalcTextSize(count_buf.data()).x > text_max_w) {
        *std::format_to_n(count_buf.data(), count_buf.size() - 1u, "{} sel.",
                          selected_count_)
             .out = '\0';
      }
      ImGui::SetCursorPos(
          ImVec2(row_start_x, row_y + std::max(0.0f, (btn_sz - line_h) * 0.5f)));
      ImGui::TextColored(SC::InfoText(), "%s", count_buf.data());
    }

    ImGui::SetCursorPos(
        ImVec2(row_start_x + std::max(0.0f, avail_w - right_w), row_y));

    if (actions_out) {
      if (action_ctx.mode == GridActionContext::Mode::SuggestionTargets) {
        const bool has_row = action_ctx.selected_rule_row.has_value();
        std::array<char, 96> tip_buf{};
        const char *tip = "Select a rule row first";
        if (has_row) {
          *std::format_to_n(tip_buf.data(), tip_buf.size() - 1u,
                            "Add selected items to Rule #{} (+Target)",
                            *action_ctx.selected_rule_row + 1u)
               .out = '\0';
          tip = tip_buf.data();
        }
        if (Utils::RenderSquareIconButton("add_sel_targets",
                                          ICON_FA_SQUARE_PLUS, tip, false,
                                          !has_row, SC::INFO, btn_sz) &&
            has_row) {
          std::vector<uint16_t> ids;
          collectSelectedIds(entry_item_ids, ids);
          if (!ids.empty()) {
            actions_out->push_back(AddTargetsToRuleAction{
                .row = *action_ctx.selected_rule_row,
                .item_ids = std::move(ids),
            });
          }
        }
      } else {
        if (Utils::RenderSquareIconButton("add_sel_rules", ICON_FA_SQUARE_PLUS,
                                          "Add selected items as new rules",
                                          false, false, SC::INFO, btn_sz)) {
          std::vector<uint16_t> ids;
          collectSelectedIds(entry_item_ids, ids);
          if (!ids.empty()) {
            actions_out->push_back(AddRuleSourcesAction{std::move(ids)});
          }
        }
      }
      ImGui::SameLine(0.0f, kBtnGap);
    }

    if (Utils::RenderSquareIconButton("clear_sel", ICON_FA_XMARK,
                                      "Clear selection (Esc)", false, false,
                                      SC::INFO, btn_sz)) {
      clear();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(1);
}

} // namespace MapEditor::UI::Dialogs
