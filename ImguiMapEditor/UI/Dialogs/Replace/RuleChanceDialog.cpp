#include "UI/Dialogs/Replace/RuleChanceDialog.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Services/Replace/RuleModel.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
constexpr const char *kPopupTitle = "Edit Replacement Chances###RuleChanceDialog";
constexpr ImGuiWindowFlags kPopupFlags =
    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize;

void scaleProbabilitiesToBudget(std::vector<int32_t> &probs) noexcept {
  int64_t total = 0;
  for (int32_t &p : probs) {
    p = std::max<int32_t>(0, p);
    total += p;
  }
  if (total <= Domain::Replace::kChanceMax || total <= 0) {
    return;
  }
  int32_t assigned = 0;
  for (size_t i = 0; i < probs.size(); ++i) {
    const int32_t scaled = static_cast<int32_t>(
        (static_cast<int64_t>(probs[i]) * Domain::Replace::kChanceMax) / total);
    const int32_t clamped =
        std::min(scaled, std::max<int32_t>(0, Domain::Replace::kChanceMax - assigned));
    probs[i] = clamped;
    assigned += clamped;
  }
}

void drawTargetThumbnail(const Domain::ItemDefinitionStore *item_store,
                         Services::SpriteManager *sprite_manager,
                         uint16_t item_id, const PaletteSlotColors &colors) {
  constexpr float kIconSz = 28.0f;
  const float slot_sz = kIconSz + 2.0f * kPaletteSlotIconInset;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(slot_sz, slot_sz));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 s_min(std::floor(pos.x), std::floor(pos.y));
  const ImVec2 s_max(s_min.x + slot_sz, s_min.y + slot_sz);
  drawSunkenSlotChrome(dl, s_min, s_max, false, false, colors);

  const ImVec2 i_min(s_min.x + kPaletteSlotIconInset,
                     s_min.y + kPaletteSlotIconInset);
  const ImVec2 i_max(s_max.x - kPaletteSlotIconInset,
                     s_max.y - kPaletteSlotIconInset);

  Utils::ResolvedBrushPreview preview{};
  preview.fallbackLabel = "?";
  if (item_store && sprite_manager && item_id != 0u) {
    if (const Domain::ItemType *type = item_store->getItemTypeByServerId(item_id)) {
      preview.texture = Utils::GetItemPreview(*sprite_manager, type);
      preview.isItem = true;
      preview.previewId = item_id;
    }
  }
  drawSlotSprite(dl, i_min, i_max, preview, colors);
}

} // namespace

void RuleChanceDialog::open(size_t row, const Domain::Replace::RuleGroup &group) {
  if (pending_close_title_ == kPopupTitle) {
    pending_close_title_.clear();
  }
  row_ = row;
  target_ids_.clear();
  probabilities_.clear();
  target_ids_.reserve(group.targets.size());
  probabilities_.reserve(group.targets.size());
  for (const auto &target : group.targets) {
    target_ids_.push_back(target.id);
    probabilities_.push_back(target.probability);
  }
  scaleProbabilitiesToBudget(probabilities_);
  should_open_ = true;
}

void RuleChanceDialog::reset() noexcept {
  if (is_open_) {
    pending_close_title_ = kPopupTitle;
  }
  should_open_ = false;
  is_open_ = false;
  row_ = 0u;
  target_ids_.clear();
  probabilities_.clear();
}

int32_t RuleChanceDialog::sumOfOthers(size_t exclude_idx) const noexcept {
  int32_t sum = 0;
  for (size_t i = 0; i < probabilities_.size(); ++i) {
    if (i != exclude_idx) {
      sum += std::max<int32_t>(0, probabilities_[i]);
    }
  }
  return sum;
}

int32_t RuleChanceDialog::totalProbability() const noexcept {
  int32_t sum = 0;
  for (const int32_t p : probabilities_) {
    sum += std::max<int32_t>(0, p);
  }
  return sum;
}

void RuleChanceDialog::distributeEvenly() {
  if (probabilities_.empty()) {
    return;
  }
  probabilities_ =
      Services::Replace::RuleModel::computeEvenProbabilities(probabilities_.size());
}

RuleChanceDialog::Result
RuleChanceDialog::render(const Domain::ItemDefinitionStore *item_store,
                         Services::SpriteManager *sprite_manager) {
  Utils::drainPendingPopupModalClose(pending_close_title_, kPopupFlags);

  if (!should_open_ && !is_open_) {
    return {};
  }

  Result result{};
  result.row = row_;

  if (should_open_) {
    ImGui::OpenPopup(kPopupTitle);
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 0.0f), ImVec2(640.0f, 520.0f));

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr, kPopupFlags)) {
    {
      Typography::ScopedFont title_font(Typography::Role::Body,
                                        Typography::Weight::Bold);
      std::array<char, 64> header{};
      *std::format_to_n(header.data(), header.size() - 1u,
                        "Rule #{} Target Probabilities", row_ + 1u)
           .out = '\0';
      ImGui::TextColored(SC::HeaderText(), "%s", header.data());
    }
    ImGui::Spacing();

    const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
    const float list_h =
        std::min(280.0f, std::max(72.0f, static_cast<float>(target_ids_.size()) * 42.0f + 12.0f));

    if (ImGui::BeginChild("##ChanceTargetList", ImVec2(480.0f, list_h),
                          ImGuiChildFlags_Borders)) {
      for (size_t i = 0; i < target_ids_.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const uint16_t item_id = target_ids_[i];
        const Domain::ItemType *type =
            item_store ? item_store->getItemTypeByServerId(item_id) : nullptr;

        drawTargetThumbnail(item_store, sprite_manager, item_id, slot_colors);
        ImGui::SameLine();

        ImGui::BeginGroup();
        const std::string display_name = formatRawDisplayName(item_id, type);
        ImGui::TextUnformatted(display_name.data(),
                               display_name.data() + display_name.size());

        const int32_t others = sumOfOthers(i);
        const int32_t max_allowed =
            std::max<int32_t>(0, Domain::Replace::kChanceMax - others);
        int val = std::clamp<int>(probabilities_[i], 0, Domain::Replace::kChanceMax);

        ImGui::SetNextItemWidth(std::max(180.0f, ImGui::GetContentRegionAvail().x - 56.0f));
        if (ImGui::SliderInt("##chance_slider", &val, 0,
                             Domain::Replace::kChanceMax, "%d%%")) {
          probabilities_[i] = std::clamp<int32_t>(val, 0, max_allowed);
        }
        ImGui::SameLine();
        std::array<char, 16> pct_buf{};
        *std::format_to_n(pct_buf.data(), pct_buf.size() - 1u, "{}%",
                          probabilities_[i])
             .out = '\0';
        ImGui::TextColored(probabilities_[i] > 0 ? SC::TextPrimary() : SC::TextDim(),
                           "%s", pct_buf.data());
        ImGui::EndGroup();

        if (i + 1u < target_ids_.size()) {
          ImGui::Separator();
        }
        ImGui::PopID();
      }
    }
    ImGui::EndChild();

    ImGui::Spacing();
    const int32_t total = totalProbability();
    const int32_t remaining =
        std::max<int32_t>(0, Domain::Replace::kChanceMax - total);
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      std::array<char, 160> summary{};
      if (total < Domain::Replace::kChanceMax) {
        *std::format_to_n(
             summary.data(), summary.size() - 1u,
             "Total {}% - {}% of matches change, {}% left unchanged.", total,
             total, remaining)
             .out = '\0';
        ImGui::TextColored(SC::WarningText(), "%s", summary.data());
      } else {
        *std::format_to_n(
             summary.data(), summary.size() - 1u,
             "Total 100% - every match changes, split between the targets above.")
             .out = '\0';
        ImGui::TextColored(SC::SuccessText(), "%s", summary.data());
      }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Pattern A right-aligned equal-width cluster:
    // [Apply] [Distribute Evenly] [Cancel]
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
    constexpr const char *kApplyLabel = ICON_FA_CHECK " Apply";
    constexpr const char *kDistributeLabel = ICON_FA_SCALE_BALANCED " Distribute Evenly";
    constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";

    const float btn_w = std::max(
        104.0f,
        std::max({ImGui::CalcTextSize(kApplyLabel).x,
                  ImGui::CalcTextSize(kDistributeLabel).x,
                  ImGui::CalcTextSize(kCancelLabel).x}) +
            pad_x);
    const float gap = style.ItemSpacing.x;
    const float total_w = btn_w * 3.0f + gap * 2.0f;
    const float start_x =
        std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

    // Primary CTA: Apply
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(kApplyLabel, ImVec2(btn_w, 0.0f))) {
      result.status = Status::Applied;
      result.probabilities = probabilities_;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    ImGui::PopStyleColor(4);

    ImGui::SameLine(0.0f, gap);

    // Secondary action: Distribute Evenly
    if (ImGui::Button(kDistributeLabel, ImVec2(btn_w, 0.0f))) {
      distributeEvenly();
    }
    Utils::SetTooltipOnHover("Split 100% evenly across all targets");

    ImGui::SameLine(0.0f, gap);

    // Neutral dismissal strictly last: Cancel
    if (ImGui::Button(kCancelLabel, ImVec2(btn_w, 0.0f))) {
      result.status = Status::Cancelled;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive()) {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        result.status = Status::Cancelled;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      } else if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                 ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        result.status = Status::Applied;
        result.probabilities = probabilities_;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      }
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result.status = Status::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI::Dialogs
