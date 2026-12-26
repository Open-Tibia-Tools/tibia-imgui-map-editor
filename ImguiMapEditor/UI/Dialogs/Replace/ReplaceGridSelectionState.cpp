#include "UI/Dialogs/Replace/ReplaceGridSelectionState.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"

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
    std::span<const uint16_t> entry_item_ids, ReplaceActionList *actions_out) {
  const ImVec4 bar_bg = SC::BadgeBg(SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, bar_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 3.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 3.0f));
  const float bar_h = ImGui::GetFrameHeight() + 6.0f;
  if (ImGui::BeginChild("##GridMultiSelBar", ImVec2(0.0f, bar_h),
                        ImGuiChildFlags_Borders,
                        ImGuiWindowFlags_NoScrollbar |
                            ImGuiWindowFlags_NoScrollWithMouse)) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float btn_h = ImGui::GetFrameHeight();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    constexpr const char *kAddLabel = "+Rules";
    constexpr const char *kClrLabel = "Clr";
    const float pad_x = ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
    const float add_w = ImGui::CalcTextSize(kAddLabel).x + pad_x;
    const float clr_w = ImGui::CalcTextSize(kClrLabel).x + pad_x;
    const float btn_w = actions_out ? std::max(add_w, clr_w) : clr_w;
    const float right_w = (actions_out ? (btn_w + 4.0f) : 0.0f) + btn_w;

    std::array<char, 48> count_buf{};
    if (avail_w < 225.0f) {
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u, "{} sel.",
                        selected_count_)
           .out = '\0';
    } else {
      *std::format_to_n(count_buf.data(), count_buf.size() - 1u,
                        "{} items selected", selected_count_)
           .out = '\0';
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::InfoText(), "%s", count_buf.data());

    const float target_x =
        ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - right_w;
    const float prev_right = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
    ImGui::SameLine();
    if (target_x > prev_right + 4.0f) {
      ImGui::SetCursorPosX(target_x);
    }

    if (actions_out) {
      ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            SC::Lighten(SC::INFO, 0.08f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
      if (ImGui::Button(kAddLabel, ImVec2(btn_w, btn_h))) {
        std::vector<uint16_t> ids;
        collectSelectedIds(entry_item_ids, ids);
        if (!ids.empty()) {
          actions_out->push_back(AddRuleSourcesAction{std::move(ids)});
        }
      }
      ImGui::PopStyleColor(4);
      Utils::SetTooltipOnHover("Add selected items as separate rules");
      ImGui::SameLine(0.0f, 4.0f);
    }

    ImVec4 clr_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
    clr_bg.w *= 0.55f;
    ImGui::PushStyleColor(ImGuiCol_Button, clr_bg);
    if (ImGui::Button(kClrLabel, ImVec2(btn_w, btn_h))) {
      clear();
    }
    ImGui::PopStyleColor(1);
    Utils::SetTooltipOnHover("Clear multi-selection (Esc)");
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(1);
}

} // namespace MapEditor::UI::Dialogs
