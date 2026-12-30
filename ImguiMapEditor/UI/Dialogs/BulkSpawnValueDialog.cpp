#include "UI/Dialogs/BulkSpawnValueDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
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

  escape_guard_.reset();
  should_open_ = true;
  focus_input_on_open_ = true;
}

void BulkSpawnValueDialog::reset() noexcept {
  should_open_ = false;
  is_open_ = false;
  focus_input_on_open_ = false;
  options_ = {};
  value_ = Services::Selection::kMinSpawnSize;
  current_values_differ_ = false;
  size_target_ = BulkSpawnSizeTarget::Both;
  include_alternatives_ = false;
  alternatives_checkbox_label_.clear();
  escape_guard_.reset();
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
  if (!enabled) {
    Utils::SetActionTooltip(
        false, {},
        target == BulkSpawnSizeTarget::MonsterOnly
            ? "No monster spawns in selection"
            : "No NPC spawns in selection");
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
  const std::array<Utils::ModalButtonSpec, 2> buttons{{
      {
          .label = ICON_FA_CHECK " Apply",
          .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
          .enabled_tooltip = "Apply value to selection (Enter)",
      },
      {
          .label = ICON_FA_XMARK " Cancel",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Cancel without changes (Esc)",
      },
  }};
  const int clicked = Utils::renderPatternAFooter(
      buttons, nullptr, Config::UI::DIALOG_BUTTON_WIDTH);
  apply_clicked = (clicked == 0);
  cancel_clicked = (clicked == 1);
}

BulkSpawnValueDialog::Result BulkSpawnValueDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool just_opened = should_open_;
  if (should_open_) {
    should_open_ = false;
    is_open_ = true;
    focus_input_on_open_ = true;
  }

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), just_opened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f * dpi, 0.0f),
                                      ImVec2(560.0f * dpi, 420.0f * dpi));

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  if (ImGui::Begin(options_.title.c_str(), nullptr, kFlags)) {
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

    const bool enter_key = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);

    ImGui::SetNextItemWidth(140.0f);
    int input_val = static_cast<int>(value_);
    const bool input_submitted_or_stepped = ImGui::InputInt(
        "##BulkSpawnValue", &input_val, 1, 5,
        ImGuiInputTextFlags_AutoSelectAll |
            ImGuiInputTextFlags_EnterReturnsTrue);
    const bool input_enter_submitted =
        input_submitted_or_stepped && enter_key;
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
    const bool popup_blocking =
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool enter_pressed =
        !ImGui::IsWindowAppearing() && !popup_blocking &&
        (input_enter_submitted ||
         (focused && !combo_open && !ImGui::IsAnyItemActive() && enter_key));
    const bool esc_pressed = escape_guard_.consumeEscapeIfSafe(combo_open);

    if (apply_clicked) {
      result = Result::Confirmed;
    } else if (cancel_clicked) {
      result = Result::Cancelled;
    } else if (enter_pressed) {
      result = Result::Confirmed;
    } else if (esc_pressed) {
      result = Result::Cancelled;
    }

    if (result != Result::None) {
      is_open_ = false;
      escape_guard_.reset();
    }
  }
  ImGui::End();

  return result;
}

} // namespace MapEditor::UI
