#include "UI/Dialogs/Replace/RuleChanceEditor.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Services/Replace/BrushAutoMatcher.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <span>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
constexpr const char *kChancePopoverId = "##RuleChanceBudgetPopover";
constexpr float kBudgetBarHeight = 6.0f;
constexpr float kScrubDeadzonePx = 3.0f;

[[nodiscard]] ImVec4 segmentColorForIndex(size_t idx, bool light_theme) noexcept {
  constexpr std::array<ImVec4, 6> kPalette{{
      SC::INFO, SC::SAVED, SC::WARNING, SC::DANGER,
      ImVec4{0.62f, 0.45f, 0.90f, 1.0f}, ImVec4{0.25f, 0.78f, 0.82f, 1.0f},
  }};
  const ImVec4 base = kPalette[idx % kPalette.size()];
  return light_theme ? SC::Darken(base, 0.08f) : base;
}

[[nodiscard]] std::vector<int32_t>
distributeProportionally(std::span<const int32_t> weights, int32_t budget) {
  const size_t n = weights.size();
  const int32_t safe_budget = std::max<int32_t>(0, budget);
  std::vector<int32_t> out(n, 0);
  if (n == 0u || safe_budget == 0) return out;

  int64_t sum = 0;
  for (const int32_t w : weights) sum += std::max<int32_t>(0, w);
  if (sum <= 0) {
    const double step = static_cast<double>(safe_budget) / static_cast<double>(n);
    int32_t prev = 0;
    for (size_t i = 0u; i < n; ++i) {
      const int32_t curr = static_cast<int32_t>(std::lround(static_cast<double>(i + 1u) * step));
      out[i] = std::max<int32_t>(0, curr - prev);
      prev = curr;
    }
    return out;
  }

  std::vector<std::pair<int64_t, size_t>> rem;
  rem.reserve(n);
  int32_t assigned = 0;
  for (size_t i = 0u; i < n; ++i) {
    const int64_t numer = static_cast<int64_t>(std::max<int32_t>(0, weights[i])) * safe_budget;
    out[i] = static_cast<int32_t>(numer / sum);
    assigned += out[i];
    rem.emplace_back(numer % sum, i);
  }
  int32_t leftover = safe_budget - assigned;
  if (leftover > 0) {
    std::stable_sort(rem.begin(), rem.end(), [](const auto &a, const auto &b) {
      return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    for (size_t i = 0u; i < rem.size() && leftover > 0; ++i, --leftover) ++out[rem[i].second];
  }
  return out;
}

[[nodiscard]] std::vector<int32_t>
computeEditedProbabilities(std::span<const int32_t> base, size_t edited_idx,
                           int32_t requested, uint64_t locked_mask, bool force_fill_100) {
  const size_t n = base.size();
  std::vector<int32_t> next(base.begin(), base.end());
  if (edited_idx >= n) return next;

  int32_t locked_sum = 0, unlocked_others_sum = 0;
  std::vector<size_t> unlocked_indices;
  std::vector<int32_t> unlocked_weights;
  for (size_t i = 0u; i < n; ++i) {
    const int32_t p = std::clamp<int32_t>(base[i], 0, Domain::Replace::kChanceMax);
    next[i] = p;
    if (i == edited_idx) continue;
    if (i < 64u && (((locked_mask >> i) & 1ULL) != 0ULL)) {
      locked_sum += p;
    } else {
      unlocked_others_sum += p;
      unlocked_indices.push_back(i);
      unlocked_weights.push_back(p);
    }
  }

  const int32_t clamped = std::clamp<int32_t>(
      requested, 0, std::max<int32_t>(0, Domain::Replace::kChanceMax - locked_sum));
  next[edited_idx] = clamped;

  const int32_t avail_unlocked =
      std::max<int32_t>(0, Domain::Replace::kChanceMax - locked_sum - clamped);
  if (!unlocked_indices.empty() &&
      (force_fill_100 || unlocked_others_sum > avail_unlocked)) {
    const auto redistributed = distributeProportionally(unlocked_weights, avail_unlocked);
    for (size_t k = 0u; k < unlocked_indices.size(); ++k) next[unlocked_indices[k]] = redistributed[k];
  }
  return next;
}

void drawSmallTargetIcon(const Domain::ItemDefinitionStore *store,
                         Services::SpriteManager *sprites, uint16_t item_id,
                         const PaletteSlotColors &colors) {
  constexpr float kIconSz = 20.0f;
  const float slot_sz = kIconSz + 2.0f * kPaletteSlotIconInset;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(slot_sz, slot_sz));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 s_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 s_max(s_min.x + slot_sz, s_min.y + slot_sz);
  drawSunkenSlotChrome(dl, s_min, s_max, false, false, colors);

  Utils::ResolvedBrushPreview preview{};
  preview.fallbackLabel = "?";
  if (store && sprites && item_id != 0u) {
    if (const Domain::ItemType *type = store->getItemTypeByServerId(item_id)) {
      preview.texture = Utils::GetItemPreview(*sprites, type);
      preview.isItem = true;
      preview.previewId = item_id;
    }
  }
  drawSlotSprite(dl, ImVec2(s_min.x + kPaletteSlotIconInset, s_min.y + kPaletteSlotIconInset),
                 ImVec2(s_max.x - kPaletteSlotIconInset, s_max.y - kPaletteSlotIconInset),
                 preview, colors);
}

} // namespace

void RuleChanceEditor::reset() noexcept {
  scrubbing_ = scrub_dragged_ = scrub_undo_pushed_ = false;
  scrub_base_probs_.clear();
  popover_open_requested_ = popover_active_ = popover_slider_undo_pushed_ = false;
  locked_mask_ = 0ULL;
}

bool RuleChanceEditor::isTargetLocked(size_t idx) const noexcept {
  return idx < 64u && ((locked_mask_ >> idx) & 1ULL) != 0ULL;
}

void RuleChanceEditor::toggleTargetLock(size_t idx) noexcept {
  if (idx < 64u) locked_mask_ ^= (1ULL << idx);
}

void RuleChanceEditor::renderInlineBudgetBar(size_t row, const Domain::Replace::RuleGroup &group,
                                             float width) const {
  if (group.remove || group.targets.empty() || width <= 8.0f) return;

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
  dl->AddRectFilled(b_min, b_max,
                    ImGui::ColorConvertFloat4ToU32(SC::FieldTint(SC::MUTED, light ? 0.16f : 0.22f)),
                    2.0f);

  int32_t total = 0;
  float cursor_x = b_min.x;
  for (size_t i = 0u; i < group.targets.size(); ++i) {
    const int32_t p = std::clamp<int32_t>(group.targets[i].probability, 0, Domain::Replace::kChanceMax);
    const int32_t eff = std::min(p, std::max<int32_t>(0, Domain::Replace::kChanceMax - total));
    total += eff;
    if (eff <= 0) continue;
    const float seg_w = std::max(2.0f, bar_w * (static_cast<float>(eff) /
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
                        total, unchanged).out = '\0';
    } else {
      *std::format_to_n(tip.data(), tip.size() - 1u,
                        "Chance budget: 100% allocated - every match changes").out = '\0';
    }
    Utils::SetTooltipOnHover(tip.data());
  }
}

void RuleChanceEditor::renderTargetPercentPill(
    size_t row, size_t target_idx, const Domain::Replace::RuleGroup &group, float width,
    bool dimmed, bool &open_popover_out, ReplaceActionList &actions_out) {
  open_popover_out = false;
  if (target_idx >= group.targets.size()) return;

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
    scrub_dragged_ = scrub_undo_pushed_ = false;
    scrub_base_probs_.clear();
    scrub_base_probs_.reserve(group.targets.size());
    for (const auto &t : group.targets) scrub_base_probs_.push_back(t.probability);
  }

  if (!dimmed && active && scrubbing_ && scrub_row_ == row && scrub_target_idx_ == target_idx) {
    const float dx = ImGui::GetMousePos().x - scrub_start_x_;
    if (std::abs(dx) >= kScrubDeadzonePx) scrub_dragged_ = true;
    if (scrub_dragged_) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      const ImGuiIO &io = ImGui::GetIO();
      const int32_t delta = static_cast<int32_t>(std::lround(dx / 3.0f)) * (io.KeyShift ? 5 : 1);
      const int32_t target_val =
          std::clamp<int32_t>(scrub_start_val_ + delta, 0, Domain::Replace::kChanceMax);

      std::vector<int32_t> next_probs;
      if (io.KeyAlt && scrub_base_probs_.size() > 1u) {
        next_probs = computeEditedProbabilities(scrub_base_probs_, target_idx, target_val, 0ULL, true);
      } else {
        int32_t others = 0;
        for (size_t i = 0u; i < scrub_base_probs_.size(); ++i) {
          if (i != target_idx) others += std::max<int32_t>(0, scrub_base_probs_[i]);
        }
        next_probs = scrub_base_probs_;
        next_probs[target_idx] = std::clamp<int32_t>(
            target_val, 0, std::max<int32_t>(0, Domain::Replace::kChanceMax - others));
      }

      bool changed = false;
      if (next_probs.size() == group.targets.size()) {
        for (size_t i = 0u; i < next_probs.size(); ++i) {
          if (next_probs[i] != group.targets[i].probability) { changed = true; break; }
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
    if (!scrub_dragged_ && hovered && !dimmed) open_popover_out = true;
    scrubbing_ = scrub_dragged_ = scrub_undo_pushed_ = false;
  }
  ImGui::PopID();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 p_max(p_min.x + pill_w, p_min.y + pill_h);
  const ImVec4 seg = segmentColorForIndex(target_idx, SC::IsLightTheme());
  ImVec4 bg = dimmed ? SC::FieldTint(SC::MUTED, 0.08f)
                     : (active ? SC::BadgeBg(SC::INFO)
                               : (hovered ? SC::FieldTint(seg, 0.25f) : SC::FieldTint(seg, 0.14f)));
  if (dimmed) bg.w *= 0.5f;
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);
  dl->AddRect(p_min, p_max,
              (hovered || active) && !dimmed ? ImGui::ColorConvertFloat4ToU32(SC::InfoText())
                                             : ImGui::GetColorU32(ImGuiCol_Border),
              2.0f);

  const ImVec2 tsz = ImGui::CalcTextSize(lbl.data(), res.out);
  ImVec4 fg = dimmed ? SC::TextDim() : (prob > 0 ? SC::TextPrimary() : SC::TextDim());
  if (dimmed) fg.w *= 0.55f;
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
  if (popover_row_ != row) locked_mask_ = 0ULL;
  popover_row_ = row;
  popover_anchor_ = anchor_pos;
  popover_open_requested_ = true;
}

void RuleChanceEditor::renderPopover(const ReplaceDialogRenderContext &ctx,
                                     ReplaceActionList &actions_out) {
  if (popover_open_requested_) {
    ImGui::SetNextWindowPos(popover_anchor_, ImGuiCond_Appearing);
    ImGui::OpenPopup(kChancePopoverId);
    popover_open_requested_ = false;
    popover_active_ = true;
  }

  ImGui::SetNextWindowSizeConstraints(ImVec2(360.0f, 0.0f), ImVec2(480.0f, 440.0f));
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

  if (popover_target_count_ != group->targets.size()) {
    popover_target_count_ = group->targets.size();
    locked_mask_ = 0ULL;
  }

  {
    Typography::ScopedFont hdr(Typography::Role::Body, Typography::Weight::Bold);
    std::array<char, 64> title{};
    *std::format_to_n(title.data(), title.size() - 1u, "Rule #{} Chances", popover_row_ + 1u).out =
        '\0';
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
  const auto &current_probs = probs_scratch_;

  for (size_t i = 0u; i < group->targets.size(); ++i) {
    ImGui::PushID(static_cast<int>(i));
    const uint16_t item_id = group->targets[i].id;
    const Domain::ItemType *type =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
    const bool locked = isTargetLocked(i);

    drawSmallTargetIcon(ctx.item_store, ctx.sprite_manager, item_id, slot_colors);
    ImGui::SameLine(0.0f, 6.0f);
    if (Utils::RenderSquareIconButton("lock_target", locked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN,
                                      locked ? "Locked (excluded from auto-rebalance)"
                                             : "Unlocked (click to lock during rebalancing)",
                                      locked, false, SC::WARNING, frame_h)) {
      toggleTargetLock(i);
    }
    ImGui::SameLine(0.0f, 6.0f);
    int val = std::clamp<int>(current_probs[i], 0, Domain::Replace::kChanceMax);
    ImGui::SetNextItemWidth(170.0f);
    ImGui::BeginDisabled(locked);
    const bool moved = ImGui::SliderInt("##pop_slider", &val, 0, Domain::Replace::kChanceMax, "%d%%");
    if (ImGui::IsItemActivated()) popover_slider_undo_pushed_ = false;
    if (moved && !locked) {
      auto next = computeEditedProbabilities(current_probs, i, val, locked_mask_, false);
      if (next != current_probs) {
        if (!popover_slider_undo_pushed_) {
          actions_out.push_back(BeginChanceScrubAction{popover_row_});
          popover_slider_undo_pushed_ = true;
        }
        actions_out.push_back(LiveChanceScrubAction{.row = popover_row_, .probs = std::move(next)});
      }
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 6.0f);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      const std::string lbl = formatRawDisplayName(item_id, type);
      ImGui::TextColored(SC::MutedText(), "%.*s",
                         static_cast<int>(std::min<size_t>(lbl.size(), 22u)), lbl.data());
    }
    ImGui::PopID();
  }

  ImGui::Spacing();
  renderInlineBudgetBar(popover_row_, *group, std::max(160.0f, ImGui::GetContentRegionAvail().x));
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const int32_t unchanged = std::max<int32_t>(0, Domain::Replace::kChanceMax - total);
    std::array<char, 80> sum_buf{};
    *std::format_to_n(sum_buf.data(), sum_buf.size() - 1u, "Total: {}% ({}% unchanged)",
                      total, unchanged).out = '\0';
    ImGui::TextColored(total == Domain::Replace::kChanceMax ? SC::SuccessText() : SC::WarningText(),
                       "%s", sum_buf.data());
  }
  ImGui::Spacing();

  const bool has_brush_weights =
      Services::Replace::BrushAutoMatcher::extractBrushWeightsForTargets(
          brush_ids_scratch_,
          {.item_store = ctx.item_store, .brush_registry = ctx.brush_registry}).has_value();
  bool any_unlocked = false;
  for (size_t i = 0u; i < group->targets.size(); ++i) {
    if (!isTargetLocked(i)) { any_unlocked = true; break; }
  }
  const bool can_fill = (total < Domain::Replace::kChanceMax) && any_unlocked;

  if (ImGui::Button("Even Split")) actions_out.push_back(DistributeEvenlyAction{popover_row_});
  Utils::SetTooltipOnHover("Split 100% evenly across all targets");

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!has_brush_weights);
  if (ImGui::Button("From Brush") && has_brush_weights) {
    actions_out.push_back(ApplyBrushWeightsAction{popover_row_});
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      has_brush_weights
          ? "Restore XML probabilities from the owning brush"
          : "All targets must belong to the same brush bucket to restore XML weights",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!can_fill);
  if (ImGui::Button("Fill to 100%") && can_fill) {
    int32_t locked_sum = 0;
    std::vector<size_t> unlocked_idx;
    std::vector<int32_t> unlocked_w;
    for (size_t i = 0u; i < current_probs.size(); ++i) {
      if (isTargetLocked(i)) locked_sum += std::max<int32_t>(0, current_probs[i]);
      else { unlocked_idx.push_back(i); unlocked_w.push_back(std::max<int32_t>(0, current_probs[i])); }
    }
    const auto distributed = distributeProportionally(
        unlocked_w, std::max<int32_t>(0, Domain::Replace::kChanceMax - locked_sum));
    std::vector<int32_t> filled = current_probs;
    for (size_t k = 0u; k < unlocked_idx.size(); ++k) filled[unlocked_idx[k]] = distributed[k];
    actions_out.push_back(CommitChancePopoverAction{.row = popover_row_, .probs = std::move(filled)});
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Expand unlocked targets to reach 100% total",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";
  const float close_w = std::max(
      92.0f, ImGui::CalcTextSize(kCloseLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f);
  if (const float avail_x = ImGui::GetContentRegionAvail().x; avail_x > close_w) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail_x - close_w));
  }
  if (ImGui::Button(kCloseLabel, ImVec2(close_w, 0.0f)) ||
      (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

} // namespace MapEditor::UI::Dialogs
