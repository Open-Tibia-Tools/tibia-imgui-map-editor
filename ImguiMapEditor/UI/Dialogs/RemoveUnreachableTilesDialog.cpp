#include "UI/Dialogs/RemoveUnreachableTilesDialog.h"

#include "Core/Config.h"
#include "UI/Core/Typography.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>

namespace MapEditor::UI {

namespace {

using Settings = Services::UnreachableTilesSettings;
using FloorScope = Services::UnreachableFloorScope;

constexpr const char *kDialogTitle =
    "Remove Unreachable Tiles###RemoveUnreachableTiles";

} // namespace

void RemoveUnreachableTilesDialog::open() {
  use_custom_viewport_ = false;
  custom_width_ = Settings::kDefaultCustomViewportWidth;
  custom_height_ = Settings::kDefaultCustomViewportHeight;
  multi_floor_ = true;
  floor_scope_ = FloorScope::All;
  safety_margin_ = Settings::kDefaultSafetyMargin;
  create_backup_ = true;
  escape_guard_.reset();
  should_open_ = true;
}

void RemoveUnreachableTilesDialog::close() noexcept {
  should_open_ = false;
  is_open_ = false;
  escape_guard_.reset();
}

Settings RemoveUnreachableTilesDialog::getSettings() const noexcept {
  Settings settings{};
  if (use_custom_viewport_) {
    settings.viewport_width =
        std::clamp(custom_width_, Settings::kMinViewportDimension,
                   Settings::kMaxViewportDimension);
    settings.viewport_height =
        std::clamp(custom_height_, Settings::kMinViewportDimension,
                   Settings::kMaxViewportDimension);
  } else {
    settings.viewport_width = Settings::kStandardViewportWidth;
    settings.viewport_height = Settings::kStandardViewportHeight;
  }
  settings.safety_margin = std::clamp(safety_margin_, Settings::kMinSafetyMargin,
                                      Settings::kMaxSafetyMargin);
  settings.multi_floor = multi_floor_;
  settings.floor_scope = multi_floor_ ? floor_scope_ : FloorScope::All;
  settings.create_backup = create_backup_;
  return settings;
}

void RemoveUnreachableTilesDialog::renderViewportSection() {
  ImGui::PushID("Viewport");
  ImGui::SeparatorText("Viewport Dimensions");

  if (ImGui::RadioButton("Standard Client (15 x 11)", !use_custom_viewport_)) {
    use_custom_viewport_ = false;
  }
  Utils::SetTooltipOnHover(
      "Uses the classic Tibia client screen viewport (15 x 11 tiles).");

  if (ImGui::RadioButton("Custom Viewport", use_custom_viewport_)) {
    use_custom_viewport_ = true;
  }

  ImGui::BeginDisabled(!use_custom_viewport_);
  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  ImGui::SameLine(0.0f, 14.0f * dpi);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Width:");
  ImGui::SameLine(0.0f, 6.0f * dpi);
  ImGui::SetNextItemWidth(92.0f * dpi);
  int width_val = static_cast<int>(custom_width_);
  if (ImGui::InputInt("##CustomWidth", &width_val, 1, 5)) {
    custom_width_ = std::clamp(static_cast<int32_t>(width_val),
                               Settings::kMinViewportDimension,
                               Settings::kMaxViewportDimension);
  }
  Utils::SetActionTooltip(
      use_custom_viewport_, "Viewport width in tiles (5 - 100).",
      "Switch to Custom Viewport to edit viewport width.");

  ImGui::SameLine(0.0f, 14.0f * dpi);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Height:");
  ImGui::SameLine(0.0f, 6.0f * dpi);
  ImGui::SetNextItemWidth(92.0f * dpi);
  int height_val = static_cast<int>(custom_height_);
  if (ImGui::InputInt("##CustomHeight", &height_val, 1, 5)) {
    custom_height_ = std::clamp(static_cast<int32_t>(height_val),
                                Settings::kMinViewportDimension,
                                Settings::kMaxViewportDimension);
  }
  Utils::SetActionTooltip(
      use_custom_viewport_, "Viewport height in tiles (5 - 100).",
      "Switch to Custom Viewport to edit viewport height.");
  ImGui::EndDisabled();

  ImGui::PopID();
}

void RemoveUnreachableTilesDialog::renderMultiFloorSection() {
  ImGui::PushID("MultiFloor");
  ImGui::Spacing();
  ImGui::SeparatorText("Multi-Floor Visibility");

  ImGui::Checkbox("Consider multi-floor visibility (Z-axis)", &multi_floor_);
  Utils::SetTooltipOnHover(
      "Checks viewports across visible adjacent floors with isometric floor "
      "offset projection.");

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  ImGui::Indent(22.0f * dpi);
  ImGui::BeginDisabled(!multi_floor_);

  if (ImGui::RadioButton("All Floors (0 - 15)",
                         floor_scope_ == FloorScope::All)) {
    floor_scope_ = FloorScope::All;
  }
  Utils::SetActionTooltip(
      multi_floor_,
      "Scan and remove unreachable tiles across both surface and underground "
      "layers.",
      "Enable multi-floor visibility to select a floor scope.");

  if (ImGui::RadioButton("Surface Only (0 - 7)",
                         floor_scope_ == FloorScope::SurfaceOnly)) {
    floor_scope_ = FloorScope::SurfaceOnly;
  }
  Utils::SetActionTooltip(
      multi_floor_,
      "Scan and remove unreachable tiles on surface levels only (e.g. open "
      "sea). Floors 8 - 15 are left untouched.",
      "Enable multi-floor visibility to select a floor scope.");

  if (ImGui::RadioButton("Underground Only (8 - 15)",
                         floor_scope_ == FloorScope::UndergroundOnly)) {
    floor_scope_ = FloorScope::UndergroundOnly;
  }
  Utils::SetActionTooltip(
      multi_floor_,
      "Scan and remove unreachable tiles underground only (e.g. cavern "
      "voids). Floors 0 - 7 are left untouched.",
      "Enable multi-floor visibility to select a floor scope.");

  ImGui::EndDisabled();
  ImGui::Unindent(22.0f * dpi);

  ImGui::PopID();
}

void RemoveUnreachableTilesDialog::renderCleanupOptionsSection() {
  ImGui::PushID("CleanupOptions");
  ImGui::Spacing();
  ImGui::SeparatorText("Cleanup Options");

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Safety Margin (tiles):");
  ImGui::SameLine(0.0f, 10.0f * dpi);
  ImGui::SetNextItemWidth(92.0f * dpi);
  int margin_val = static_cast<int>(safety_margin_);
  if (ImGui::InputInt("##SafetyMargin", &margin_val, 1, 2)) {
    safety_margin_ = std::clamp(static_cast<int32_t>(margin_val),
                                Settings::kMinSafetyMargin,
                                Settings::kMaxSafetyMargin);
  }
  Utils::SetTooltipOnHover(
      "Additional border margin added around viewports to prevent clipping "
      "tall sprites (0 - 10).");

  ImGui::Checkbox("Create map backup before modifying", &create_backup_);
  Utils::SetTooltipOnHover(
      "Saves a timestamped .otbm copy beside the map file before removing "
      "any tiles. Skipped for unsaved maps.");

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextDisabled(
        "Walkable tiles are never removed. Removal can be undone via Undo.");
  }

  ImGui::PopID();
}

void RemoveUnreachableTilesDialog::renderFooterButtons(
    bool &confirm_clicked, bool &cancel_clicked) const {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Pattern A right-aligned equal-width cluster: [Remove Unreachable] [Cancel]
  const std::array<Utils::ModalButtonSpec, 2> buttons{{
      {
          .label = ICON_FA_TRASH " Remove Unreachable",
          .emphasis = Utils::ModalButtonEmphasis::DestructiveAccent,
          .enabled_tooltip =
              "Analyze the active map and prompt before removing unreachable "
              "tiles.",
      },
      {
          .label = ICON_FA_XMARK " Cancel",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Close without analyzing or modifying (Esc).",
      },
  }};
  const int clicked = Utils::renderPatternAFooter(
      buttons, nullptr, Config::UI::DIALOG_BUTTON_WIDTH);
  confirm_clicked = (clicked == 0);
  cancel_clicked = (clicked == 1);
}

RemoveUnreachableTilesDialog::Result RemoveUnreachableTilesDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool just_opened = should_open_;
  if (should_open_) {
    should_open_ = false;
    is_open_ = true;
  }

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), just_opened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(420.0f * dpi, 0.0f),
                                      ImVec2(660.0f * dpi, 540.0f * dpi));

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  bool window_open = true;
  if (ImGui::Begin(kDialogTitle, &window_open, kFlags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    renderViewportSection();
    renderMultiFloorSection();
    renderCleanupOptionsSection();

    bool confirm_clicked = false;
    bool cancel_clicked = false;
    renderFooterButtons(confirm_clicked, cancel_clicked);

    const bool esc_pressed = escape_guard_.consumeEscapeIfSafe();
    if (confirm_clicked) {
      result = Result::Confirmed;
    } else if (cancel_clicked || esc_pressed || !window_open) {
      result = Result::Cancelled;
    }

    if (result != Result::None) {
      is_open_ = false;
      escape_guard_.reset();
    }
  }
  ImGui::End();

  if (result == Result::None && !window_open) {
    is_open_ = false;
    escape_guard_.reset();
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
