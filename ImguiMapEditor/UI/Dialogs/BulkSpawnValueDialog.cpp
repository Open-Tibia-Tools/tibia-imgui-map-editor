#include "UI/Dialogs/BulkSpawnValueDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <utility>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
using Services::Selection::BulkSpawnSizeTarget;

[[nodiscard]] constexpr const char *
splitTargetLabel(BulkSpawnSizeTarget target) noexcept {
  switch (target) {
  case BulkSpawnSizeTarget::Both:
    return "Monsters and NPCs";
  case BulkSpawnSizeTarget::MonsterOnly:
    return "Monster Radius Only";
  case BulkSpawnSizeTarget::NpcOnly:
    return "NPC Radius Only";
  }
  return "Monsters and NPCs";
}

} // namespace

void BulkSpawnValueDialog::open(Options options) {
  if (is_open_ && !options_.title.empty() && options_.title != options.title) {
    pending_close_title_ = std::move(options_.title);
  }
  if (pending_close_title_ == options.title) {
    pending_close_title_.clear();
  }

  options.min_value = std::max<int32_t>(1, options.min_value);
  options.max_value = std::max(options.min_value, options.max_value);
  options.initial_value =
      std::clamp(options.initial_value, options.min_value, options.max_value);
  options.monster_initial_value = std::clamp(
      options.monster_initial_value, options.min_value, options.max_value);
  options.npc_initial_value = std::clamp(
      options.npc_initial_value, options.min_value, options.max_value);

  options_ = std::move(options);
  size_target_ = options_.show_split_target_selector
                     ? options_.initial_target
                     : BulkSpawnSizeTarget::Both;
  applyTargetDefaults(size_target_);

  include_alternatives_ = options_.alternative_monster_count > 0u &&
                          options_.initial_include_alternatives;
  if (options_.alternative_monster_count > 0u) {
    alternatives_checkbox_label_ = std::format(
        "Also update weighted alternatives ({})",
        options_.alternative_monster_count);
  } else {
    alternatives_checkbox_label_.clear();
  }

  pending_test_result_ = Result::None;
  should_open_ = true;
  focus_input_on_open_ = true;
}

void BulkSpawnValueDialog::reset() noexcept {
  if (is_open_ && !options_.title.empty()) {
    pending_close_title_ = std::move(options_.title);
  }
  should_open_ = false;
  is_open_ = false;
  focus_input_on_open_ = false;
  pending_test_result_ = Result::None;
  options_ = {};
  value_ = Services::Selection::kMinSpawnSize;
  current_values_differ_ = false;
  size_target_ = BulkSpawnSizeTarget::Both;
  include_alternatives_ = false;
  alternatives_checkbox_label_.clear();
}

void BulkSpawnValueDialog::setValue(int32_t value) noexcept {
  value_ = std::clamp(value, options_.min_value, options_.max_value);
}

void BulkSpawnValueDialog::setSizeTarget(BulkSpawnSizeTarget target) noexcept {
  if (!options_.show_split_target_selector) {
    size_target_ = BulkSpawnSizeTarget::Both;
    return;
  }
  if (target == BulkSpawnSizeTarget::MonsterOnly &&
      options_.monster_spawn_count == 0u) {
    return;
  }
  if (target == BulkSpawnSizeTarget::NpcOnly &&
      options_.npc_spawn_count == 0u) {
    return;
  }
  size_target_ = target;
  applyTargetDefaults(size_target_);
}

void BulkSpawnValueDialog::applyTargetDefaults(
    BulkSpawnSizeTarget target) noexcept {
  switch (target) {
  case BulkSpawnSizeTarget::Both:
    value_ = std::clamp(options_.initial_value, options_.min_value,
                        options_.max_value);
    current_values_differ_ = options_.values_differ;
    break;
  case BulkSpawnSizeTarget::MonsterOnly:
    value_ = std::clamp(options_.monster_initial_value, options_.min_value,
                        options_.max_value);
    current_values_differ_ = options_.monster_values_differ;
    break;
  case BulkSpawnSizeTarget::NpcOnly:
    value_ = std::clamp(options_.npc_initial_value, options_.min_value,
                        options_.max_value);
    current_values_differ_ = options_.npc_values_differ;
    break;
  }
}

void BulkSpawnValueDialog::renderSplitTargetOption(
    BulkSpawnSizeTarget target, bool enabled) {
  const bool selected = (size_target_ == target);
  const ImGuiSelectableFlags flags =
      enabled ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled;
  if (ImGui::Selectable(splitTargetLabel(target), selected, flags) && enabled) {
    if (size_target_ != target) {
      setSizeTarget(target);
    }
  }
  if (selected) {
    ImGui::SetItemDefaultFocus();
  }
}

void BulkSpawnValueDialog::renderFooterButtons(
    bool &apply_clicked, bool &cancel_clicked) const {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Pattern A right-aligned equal-width/height cluster: [Apply] [Cancel]
  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  constexpr const char *kApplyLabel = ICON_FA_CHECK " Apply";
  constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";
  const float button_width = std::max(
      Config::UI::DIALOG_BUTTON_WIDTH,
      std::max(ImGui::CalcTextSize(kApplyLabel).x,
               ImGui::CalcTextSize(kCancelLabel).x) +
          pad_x);
  const float button_height = ImGui::GetFrameHeight();
  const float total_width = button_width * 2.0f + style.ItemSpacing.x;
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

  const ImVec4 accent = SC::INFO;
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
  apply_clicked =
      ImGui::Button(kApplyLabel, ImVec2(button_width, button_height));
  ImGui::PopStyleColor(4);
  Utils::SetTooltipOnHover("Apply value to selection (Enter)");

  ImGui::SameLine();

  cancel_clicked =
      ImGui::Button(kCancelLabel, ImVec2(button_width, button_height));
  Utils::SetTooltipOnHover("Cancel without changes (Esc)");
}

BulkSpawnValueDialog::Result BulkSpawnValueDialog::render() {
  Utils::drainPendingPopupModalClose(pending_close_title_);

  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup(options_.title.c_str());
    should_open_ = false;
    is_open_ = true;
    focus_input_on_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 0.0f),
                                      ImVec2(560.0f, 420.0f));

  if (ImGui::BeginPopupModal(options_.title.c_str(), nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    ImGui::TextUnformatted(options_.summary.c_str());

    if (current_values_differ_) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextDisabled("Selected items currently have mixed values.");
    }

    bool combo_open = false;
    if (options_.show_split_target_selector) {
      ImGui::Spacing();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Apply to:");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(200.0f);
      if (ImGui::BeginCombo("##BulkSpawnTarget",
                            splitTargetLabel(size_target_))) {
        combo_open = true;
        renderSplitTargetOption(BulkSpawnSizeTarget::Both, true);
        renderSplitTargetOption(BulkSpawnSizeTarget::MonsterOnly,
                                options_.monster_spawn_count > 0u);
        renderSplitTargetOption(BulkSpawnSizeTarget::NpcOnly,
                                options_.npc_spawn_count > 0u);
        ImGui::EndCombo();
      }
      Utils::SetTooltipOnHover(
          "Choose which split-spawn radius to update on OTBM5 maps");
    }

    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(options_.field_label.c_str());
    ImGui::SameLine();

    if (focus_input_on_open_) {
      ImGui::SetKeyboardFocusHere();
      focus_input_on_open_ = false;
    }

    ImGui::SetNextItemWidth(140.0f);
    int input_val = static_cast<int>(value_);
    ImGui::InputInt("##BulkSpawnValue", &input_val, 1, 5,
                    ImGuiInputTextFlags_AutoSelectAll);
    const bool enter_key = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    const bool input_enter_submitted =
        ImGui::IsItemDeactivated() && enter_key;
    value_ = std::clamp(static_cast<int32_t>(input_val), options_.min_value,
                        options_.max_value);
    if (!options_.input_tooltip.empty()) {
      Utils::SetTooltipOnHover(options_.input_tooltip);
    }

    if (options_.hint_kind == ValueHintKind::SpawnRadiusArea) {
      const int area = static_cast<int>(value_) * 2 + 1;
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextDisabled("Area: %dx%d tiles", area, area);
    } else if (options_.hint_kind == ValueHintKind::SpawnTimerSeconds) {
      const int minutes = static_cast<int>(value_ / 60);
      const int seconds = static_cast<int>(value_ % 60);
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextDisabled("(%d min %d sec)", minutes, seconds);
    }

    if (options_.alternative_monster_count > 0u) {
      ImGui::Spacing();
      ImGui::Checkbox(alternatives_checkbox_label_.c_str(),
                      &include_alternatives_);
      Utils::SetTooltipOnHover(
          "Also update respawn timers on weighted alternative monsters");
    }

    bool apply_clicked = false;
    bool cancel_clicked = false;
    renderFooterButtons(apply_clicked, cancel_clicked);

    const bool focused =
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool enter_pressed =
        input_enter_submitted ||
        (focused && !combo_open && !ImGui::IsAnyItemActive() && enter_key);
    const bool esc_pressed =
        focused && !combo_open && ImGui::IsKeyPressed(ImGuiKey_Escape);

    if (pending_test_result_ != Result::None) {
      result = std::exchange(pending_test_result_, Result::None);
    } else if (apply_clicked || enter_pressed) {
      result = Result::Confirmed;
    } else if (cancel_clicked || esc_pressed) {
      result = Result::Cancelled;
    }

    if (result != Result::None) {
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    pending_test_result_ = Result::None;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
