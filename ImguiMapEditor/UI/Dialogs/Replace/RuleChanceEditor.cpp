#include "UI/Dialogs/Replace/RuleChanceEditor.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "Services/Replace/RuleModel.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>
#include <span>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
using Services::Replace::ProbabilityRebalanceMode;
using Services::Replace::RuleModel;

constexpr const char *kChancePopoverId = "##RuleChanceBudgetPopover";
constexpr float kBudgetBarHeight = 6.0f;
constexpr float kScrubDeadzonePx = 3.0f;
constexpr float kPopoverPreviewSlotSize = 24.0f;
constexpr float kPopoverRowsScrollMaxHeight = 240.0f;

[[nodiscard]] ImVec4 segmentColorForIndex(size_t idx, bool light_theme) noexcept {
  constexpr std::array<ImVec4, 6> kPalette{{
      SC::INFO, SC::SAVED, SC::WARNING, SC::DANGER,
      ImVec4{0.62f, 0.45f, 0.90f, 1.0f}, ImVec4{0.25f, 0.78f, 0.82f, 1.0f},
  }};
  const ImVec4 base = kPalette[idx % kPalette.size()];
  return light_theme ? SC::Darken(base, 0.08f) : base;
}

} // namespace

void RuleChanceEditor::reset() noexcept {
  scrubbing_ = false;
  scrub_dragged_ = false;
  scrub_undo_pushed_ = false;
  scrub_base_probs_.clear();
  popover_open_requested_ = false;
  popover_active_ = false;
  popover_slider_undo_pushed_ = false;
  popover_target_count_ = 0u;
  locked_flags_.clear();
  brush_weights_cache_valid_ = false;
  cached_has_brush_weights_ = false;
}

bool RuleChanceEditor::isTargetLocked(size_t idx) const noexcept {
  return idx < locked_flags_.size() && locked_flags_[idx] != 0u;
}

void RuleChanceEditor::toggleTargetLock(size_t idx) {
  if (idx >= locked_flags_.size()) {
    locked_flags_.resize(idx + 1u, 0u);
  }
  locked_flags_[idx] = (locked_flags_[idx] == 0u) ? uint8_t{1u} : uint8_t{0u};
}

bool RuleChanceEditor::queryHasBrushWeightsCached(
    const ReplaceDialogRenderContext &ctx, size_t row,
    std::span<const uint16_t> target_ids) {
  const uint64_t rules_rev = ctx.rule_model ? ctx.rule_model->getRevision() : 0u;
  if (brush_weights_cache_valid_ && cached_brush_weights_row_ == row &&
      cached_brush_weights_rules_rev_ == rules_rev &&
      cached_brush_weights_brush_epoch_ == ctx.brush_epoch &&
      cached_brush_weights_catalog_epoch_ == ctx.catalog_epoch &&
      cached_brush_weights_item_store_ == ctx.item_store &&
      cached_brush_weights_registry_ == ctx.brush_registry) {
    return cached_has_brush_weights_;
  }

  cached_has_brush_weights_ =
      Services::Replace::BrushAutoMatcher::extractBrushWeightsForTargets(
          target_ids,
          {.item_store = ctx.item_store, .brush_registry = ctx.brush_registry})
          .has_value();
  cached_brush_weights_row_ = row;
  cached_brush_weights_rules_rev_ = rules_rev;
  cached_brush_weights_brush_epoch_ = ctx.brush_epoch;
  cached_brush_weights_catalog_epoch_ = ctx.catalog_epoch;
  cached_brush_weights_item_store_ = ctx.item_store;
  cached_brush_weights_registry_ = ctx.brush_registry;
  brush_weights_cache_valid_ = true;
  return cached_has_brush_weights_;
}

void RuleChanceEditor::renderInlineBudgetBar(size_t row,
                                             const Domain::Replace::RuleGroup &group,
                                             float width) const {
  if (group.remove || group.targets.empty() || width <= 8.0f) {
    return;
  }

  const float bar_w = std::floor(width);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::PushID(static_cast<int>(row));
  ImGui::InvisibleButton("##budget_bar", ImVec2(bar_w, kBudgetBarHeight));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 b_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 b_max(b_min.x + bar_w, b_min.y + kBudgetBarHeight);
  const bool light = SC::IsLightTheme();
  dl->AddRectFilled(
      b_min, b_max,
      ImGui::ColorConvertFloat4ToU32(SC::FieldTint(SC::MUTED, light ? 0.16f : 0.22f)),
      2.0f);

  int32_t total = 0;
  float cursor_x = b_min.x;
  for (size_t i = 0u; i < group.targets.size(); ++i) {
    const int32_t p =
        std::clamp<int32_t>(group.targets[i].probability, 0, Domain::Replace::kChanceMax);
    const int32_t eff = std::min(p, std::max<int32_t>(0, Domain::Replace::kChanceMax - total));
    total += eff;
    if (eff <= 0) {
      continue;
    }
    const float seg_w = std::max(
        2.0f, bar_w * (static_cast<float>(eff) /
                       static_cast<float>(Domain::Replace::kChanceMax)));
    const float x1 = std::min(b_max.x, cursor_x + seg_w);
    if (x1 > cursor_x) {
      dl->AddRectFilled(ImVec2(cursor_x, b_min.y), ImVec2(x1, b_max.y),
                        ImGui::ColorConvertFloat4ToU32(segmentColorForIndex(i, light)), 1.0f);
      cursor_x = x1;
    }
  }
  dl->AddRect(b_min, b_max, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);

  if (hovered) {
    const int32_t unchanged = std::max<int32_t>(0, Domain::Replace::kChanceMax - total);
    std::array<char, 96> tip{};
    if (unchanged > 0) {
      *std::format_to_n(tip.data(), tip.size() - 1u,
                        "Chance budget: {}% allocated | {}% of matches stay unchanged",
                        total, unchanged)
           .out = '\0';
    } else {
      *std::format_to_n(tip.data(), tip.size() - 1u,
                        "Chance budget: 100% allocated - every match changes")
           .out = '\0';
    }
    Utils::SetTooltipOnHover(tip.data());
  }
}

void RuleChanceEditor::renderTargetPercentPill(
    size_t row, size_t target_idx, const Domain::Replace::RuleGroup &group, float width,
    bool dimmed, bool &open_popover_out, ReplaceActionList &actions_out) {
  open_popover_out = false;
  if (target_idx >= group.targets.size()) {
    return;
  }

  const int32_t prob =
      std::clamp<int32_t>(group.targets[target_idx].probability, 0, Domain::Replace::kChanceMax);
  std::array<char, 16> lbl{};
  const auto res = std::format_to_n(lbl.data(), lbl.size() - 1u, "{}%", prob);
  *res.out = '\0';

  Typography::ScopedFont small_font(Typography::Role::Small);
  const float pill_h = std::ceil(ImGui::GetTextLineHeight() + 4.0f);
  const float pill_w = std::max(28.0f, std::floor(width));
  const ImVec2 pos = ImGui::GetCursorScreenPos();

  ImGui::PushID(static_cast<int>(target_idx));
  ImGui::InvisibleButton("##pct_scrub", ImVec2(pill_w, pill_h));
  const bool hovered = ImGui::IsItemHovered();
  const bool active = ImGui::IsItemActive();

  if (!dimmed && ImGui::IsItemActivated()) {
    scrubbing_ = true;
    scrub_row_ = row;
    scrub_target_idx_ = target_idx;
    scrub_start_x_ = ImGui::GetMousePos().x;
    scrub_start_val_ = prob;
    scrub_dragged_ = false;
    scrub_undo_pushed_ = false;
    scrub_base_probs_.clear();
    scrub_base_probs_.reserve(group.targets.size());
    for (const auto &t : group.targets) {
      scrub_base_probs_.push_back(t.probability);
    }
  }

  if (!dimmed && active && scrubbing_ && scrub_row_ == row &&
      scrub_target_idx_ == target_idx) {
    const float dx = ImGui::GetMousePos().x - scrub_start_x_;
    if (std::abs(dx) >= kScrubDeadzonePx) {
      scrub_dragged_ = true;
    }
    if (scrub_dragged_) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      const ImGuiIO &io = ImGui::GetIO();
      const int32_t delta =
          static_cast<int32_t>(std::lround(dx / 3.0f)) * (io.KeyShift ? 5 : 1);
      const int32_t target_val =
          std::clamp<int32_t>(scrub_start_val_ + delta, 0, Domain::Replace::kChanceMax);

      std::vector<int32_t> next_probs;
      if (io.KeyAlt && scrub_base_probs_.size() > 1u) {
        next_probs = RuleModel::rebalanceWithLocks(
            scrub_base_probs_, target_idx, target_val, {},
            ProbabilityRebalanceMode::FillBudget);
      } else {
        int32_t others = 0;
        for (size_t i = 0u; i < scrub_base_probs_.size(); ++i) {
          if (i != target_idx) {
            others += std::max<int32_t>(0, scrub_base_probs_[i]);
          }
        }
        next_probs = scrub_base_probs_;
        next_probs[target_idx] = std::clamp<int32_t>(
            target_val, 0, std::max<int32_t>(0, Domain::Replace::kChanceMax - others));
      }

      bool changed = false;
      if (next_probs.size() == group.targets.size()) {
        for (size_t i = 0u; i < next_probs.size(); ++i) {
          if (next_probs[i] != group.targets[i].probability) {
            changed = true;
            break;
          }
        }
      }
      if (changed) {
        if (!scrub_undo_pushed_) {
          actions_out.push_back(BeginChanceScrubAction{row});
          scrub_undo_pushed_ = true;
        }
        actions_out.push_back(LiveChanceScrubAction{.row = row, .probs = std::move(next_probs)});
      }
    }
  }

  if (ImGui::IsItemDeactivated() && scrubbing_ && scrub_row_ == row &&
      scrub_target_idx_ == target_idx) {
    if (!scrub_dragged_ && hovered && !dimmed) {
      open_popover_out = true;
    }
    scrubbing_ = false;
    scrub_dragged_ = false;
    scrub_undo_pushed_ = false;
  }
  ImGui::PopID();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 p_max(p_min.x + pill_w, p_min.y + pill_h);
  const ImVec4 seg = segmentColorForIndex(target_idx, SC::IsLightTheme());
  ImVec4 bg = dimmed ? SC::FieldTint(SC::MUTED, 0.08f)
                     : (active ? SC::BadgeBg(SC::INFO)
                               : (hovered ? SC::FieldTint(seg, 0.25f) : SC::FieldTint(seg, 0.14f)));
  if (dimmed) {
    bg.w *= 0.5f;
  }
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->AddRect(p_min, p_max,
              (hovered || active) && !dimmed ? ImGui::ColorConvertFloat4ToU32(SC::InfoText())
                                             : ImGui::GetColorU32(ImGuiCol_Border),
              2.0f);

  const ImVec2 tsz = ImGui::CalcTextSize(lbl.data(), res.out);
  ImVec4 fg = dimmed ? SC::TextDim()
                     : (prob > 0 ? SC::TextPrimary() : SC::BadgeMutedText());
  if (dimmed) {
    fg.w *= 0.55f;
  }
  dl->AddText(ImVec2(std::floor(p_min.x + (pill_w - tsz.x) * 0.5f),
                     std::floor(p_min.y + (pill_h - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(fg), lbl.data(), res.out);

  if (hovered && !scrub_dragged_ && !dimmed) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    Utils::SetTooltipOnHover(
        "Drag horizontally to adjust % (Shift: 5% step, Alt: rebalance) | Click for budget popover");
  }
}

void RuleChanceEditor::openPopover(size_t row, ImVec2 anchor_pos) noexcept {
  if (popover_row_ != row) {
    locked_flags_.clear();
    brush_weights_cache_valid_ = false;
  }
  popover_row_ = row;
  popover_anchor_ = anchor_pos;
  popover_open_requested_ = true;
}

void RuleChanceEditor::renderPopoverTargetRow(
    size_t idx, uint16_t item_id, float frame_h,
    const ReplaceDialogRenderContext &ctx, const PaletteSlotColors &slot_colors,
    std::span<const int32_t> current_probs, ReplaceActionList &actions_out) {
  ImGui::PushID(static_cast<int>(idx));
  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  const bool locked = isTargetLocked(idx);

  const ImVec2 icon_pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(kPopoverPreviewSlotSize, kPopoverPreviewSlotSize));
  drawCompactItemPreview(ImGui::GetWindowDrawList(), icon_pos,
                         kPopoverPreviewSlotSize, item_id, ctx, slot_colors, 0);

  ImGui::SameLine(0.0f, 6.0f);
  if (Utils::RenderSquareIconButton("lock_target",
                                    locked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN,
                                    locked ? "Locked (excluded from auto-rebalance)"
                                           : "Unlocked (click to lock during rebalancing)",
                                    locked, false, SC::WARNING, frame_h)) {
    toggleTargetLock(idx);
  }

  ImGui::SameLine(0.0f, 6.0f);
  int val = std::clamp<int>(current_probs[idx], 0, Domain::Replace::kChanceMax);
  const float slider_w =
      std::clamp(ImGui::GetContentRegionAvail().x * 0.54f, 110.0f, 175.0f);
  ImGui::SetNextItemWidth(slider_w);
  ImGui::BeginDisabled(locked);
  const bool moved =
      ImGui::SliderInt("##pop_slider", &val, 0, Domain::Replace::kChanceMax, "%d%%");
  if (ImGui::IsItemActivated()) {
    popover_slider_undo_pushed_ = false;
  }
  if (moved && !locked) {
    auto next = RuleModel::rebalanceWithLocks(
        current_probs, idx, val, locked_flags_,
        ProbabilityRebalanceMode::ClampOverflowOnly);
    if (next.size() == current_probs.size() &&
        !std::equal(next.begin(), next.end(), current_probs.begin())) {
      if (!popover_slider_undo_pushed_) {
        actions_out.push_back(BeginChanceScrubAction{popover_row_});
        popover_slider_undo_pushed_ = true;
      }
      actions_out.push_back(
          LiveChanceScrubAction{.row = popover_row_, .probs = std::move(next)});
    }
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(!locked, "Drag to adjust target probability",
                          "Target is locked (unlock to edit probability)");

  ImGui::SameLine(0.0f, 6.0f);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string full_lbl = formatRawDisplayName(item_id, type);
    const float max_lbl_w = std::max(36.0f, ImGui::GetContentRegionAvail().x - 2.0f);
    std::array<char, 128> ellip_buf{};
    const std::string_view shown = ellipsizeUtf8Line(
        full_lbl, max_lbl_w, ellip_buf.data(), ellip_buf.size());
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::MutedText(), "%.*s", static_cast<int>(shown.size()),
                       shown.data());
    if (shown.size() != full_lbl.size()) {
      Utils::SetTooltipOnHover(full_lbl);
    }
  }
  ImGui::PopID();
}

void RuleChanceEditor::renderPopoverFooter(
    const ReplaceDialogRenderContext &ctx,
    const Domain::Replace::RuleGroup &group,
    std::span<const int32_t> current_probs, int32_t total,
    ReplaceActionList &actions_out) {
  renderInlineBudgetBar(popover_row_, group,
                        std::max(160.0f, ImGui::GetContentRegionAvail().x));
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const int32_t unchanged = std::max<int32_t>(0, Domain::Replace::kChanceMax - total);
    std::array<char, 80> sum_buf{};
    *std::format_to_n(sum_buf.data(), sum_buf.size() - 1u,
                      "Total: {}% ({}% unchanged)", total, unchanged)
         .out = '\0';
    ImGui::TextColored(
        total == Domain::Replace::kChanceMax ? SC::SuccessText() : SC::WarningText(),
        "%s", sum_buf.data());
  }
  ImGui::Spacing();

  const bool has_brush_weights =
      queryHasBrushWeightsCached(ctx, popover_row_, brush_ids_scratch_);
  bool any_unlocked = false;
  bool any_locked = false;
  for (size_t i = 0u; i < group.targets.size(); ++i) {
    if (isTargetLocked(i)) {
      any_locked = true;
    } else {
      any_unlocked = true;
    }
  }
  const bool can_fill = (total < Domain::Replace::kChanceMax) && any_unlocked;

  ImGui::BeginDisabled(!any_unlocked);
  if (ImGui::Button("Even Split") && any_unlocked) {
    actions_out.push_back(DistributeEvenlyAction{
        .row = popover_row_,
        .locked_flags = any_locked ? locked_flags_ : std::vector<uint8_t>{},
    });
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(
      any_unlocked,
      any_locked ? "Split remaining chance evenly across unlocked targets"
                 : "Split 100% evenly across all targets",
      "Unlock at least one target to split evenly");

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!has_brush_weights);
  if (ImGui::Button("From Brush") && has_brush_weights) {
    actions_out.push_back(ApplyBrushWeightsAction{popover_row_});
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(
      has_brush_weights, "Restore XML probabilities from the owning brush",
      "All targets must belong to the same brush bucket to restore XML weights");

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!can_fill);
  if (ImGui::Button("Fill to 100%") && can_fill) {
    auto filled = RuleModel::fillRemainingWithLocks(current_probs, locked_flags_);
    actions_out.push_back(
        CommitChancePopoverAction{.row = popover_row_, .probs = std::move(filled)});
  }
  ImGui::EndDisabled();
  Utils::SetActionTooltip(
      can_fill, "Expand unlocked targets to reach 100% total",
      !any_unlocked ? "Unlock at least one target to fill remaining budget"
                    : "Chance budget is already at 100%");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const std::array<Utils::ModalButtonSpec, 1> close_buttons{{
      {
          .label = ICON_FA_XMARK " Close",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Close chance editor (Esc)",
      },
  }};
  if (Utils::renderPatternAFooter(close_buttons, nullptr, 92.0f) == 0 ||
      (!ImGui::IsWindowAppearing() &&
       ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    ImGui::CloseCurrentPopup();
  }
}

void RuleChanceEditor::renderPopover(const ReplaceDialogRenderContext &ctx,
                                     ReplaceActionList &actions_out) {
  if (popover_open_requested_) {
    ImGui::SetNextWindowPos(popover_anchor_, ImGuiCond_Appearing);
    ImGui::OpenPopup(kChancePopoverId);
    popover_open_requested_ = false;
    popover_active_ = true;
  }

  ImGui::SetNextWindowSizeConstraints(ImVec2(360.0f, 0.0f), ImVec2(540.0f, 480.0f));
  if (!ImGui::BeginPopup(kChancePopoverId)) {
    popover_active_ = false;
    return;
  }

  const Domain::Replace::RuleGroup *group =
      ctx.rule_model ? ctx.rule_model->getRule(popover_row_) : nullptr;
  if (!group || group->remove || group->targets.empty()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    popover_active_ = false;
    return;
  }

  if (popover_target_count_ != group->targets.size() ||
      locked_flags_.size() != group->targets.size()) {
    popover_target_count_ = group->targets.size();
    locked_flags_.assign(group->targets.size(), uint8_t{0u});
  }

  {
    Typography::ScopedFont hdr(Typography::Role::Body, Typography::Weight::Bold);
    std::array<char, 64> title{};
    *std::format_to_n(title.data(), title.size() - 1u, "Rule #{} Chances",
                      popover_row_ + 1u)
         .out = '\0';
    ImGui::TextColored(SC::HeaderText(), "%s", title.data());
  }
  ImGui::Spacing();

  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const float frame_h = ImGui::GetFrameHeight();
  probs_scratch_.clear();
  probs_scratch_.reserve(group->targets.size());
  brush_ids_scratch_.clear();
  brush_ids_scratch_.reserve(group->targets.size());
  int32_t total = 0;
  for (const auto &t : group->targets) {
    probs_scratch_.push_back(t.probability);
    brush_ids_scratch_.push_back(t.id);
    total += std::max<int32_t>(0, t.probability);
  }

  const float row_h =
      std::max(frame_h, kPopoverPreviewSlotSize) + ImGui::GetStyle().ItemSpacing.y;
  const float scroll_h = std::min(
      kPopoverRowsScrollMaxHeight,
      std::max(row_h + 4.0f,
               static_cast<float>(group->targets.size()) * row_h + 4.0f));

  if (ImGui::BeginChild("##ChanceRowsScroll", ImVec2(-FLT_MIN, scroll_h),
                        ImGuiChildFlags_None)) {
    for (size_t i = 0u; i < group->targets.size(); ++i) {
      renderPopoverTargetRow(i, group->targets[i].id, frame_h, ctx, slot_colors,
                             probs_scratch_, actions_out);
    }
  }
  ImGui::EndChild();

  ImGui::Spacing();
  renderPopoverFooter(ctx, *group, probs_scratch_, total, actions_out);
  ImGui::EndPopup();
}

} // namespace MapEditor::UI::Dialogs
