#include "BrushesPanel.h"

#include "Brushes/BrushController.h"
#include "Core/CanvasToolTypes.h"
#include "Core/ICanvasModeService.h"
#include "Domain/HotkeyActionIds.h"
#include "IconsFontAwesome6.h"
#include "Services/HotkeyRegistry.h"
#include "UI/Helpers/BuiltinToolDescriptors.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <array>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Ribbon {

namespace {

[[nodiscard]] bool isRibbonBrushActive(Brushes::BrushController *controller,
                                       BuiltinToolKind kind) {
  if (!controller) {
    return false;
  }
  if (auto *builtin = resolveBuiltinToolBrush(controller, kind)) {
    return controller->isCurrentBrush(builtin);
  }
  const auto *current = controller->getCurrentBrush();
  if (!current) {
    return false;
  }
  if (kind == BuiltinToolKind::PaletteGround) {
    return current->getType() == Brushes::BrushType::Ground;
  }
  if (kind == BuiltinToolKind::PaletteRaw) {
    return current->getType() == Brushes::BrushType::Raw;
  }
  return false;
}

[[nodiscard]] bool needsTargetPaletteFocus(Brushes::BrushController *controller,
                                           BuiltinToolKind kind) {
  if (!controller) {
    return false;
  }
  switch (kind) {
  case BuiltinToolKind::PaletteGround:
  case BuiltinToolKind::PaletteRaw:
    return true;
  case BuiltinToolKind::House:
    return controller->getHouseBrush() &&
           controller->getHouseBrush()->getHouseId() == 0;
  case BuiltinToolKind::HouseExit:
    return controller->getHouseExitBrush() &&
           controller->getHouseExitBrush()->getHouseId() == 0;
  case BuiltinToolKind::Waypoint:
    return controller->getWaypointBrush() &&
           controller->getWaypointBrush()->getWaypointName().empty();
  default:
    return false;
  }
}

template <size_t N>
[[nodiscard]] const char *formatTooltipWithShortcut(
    std::array<char, N> &buf, const char *label,
    const Services::HotkeyRegistry *hotkeys, const char *action_id) {
  if (!hotkeys || !action_id) {
    return label;
  }
  const auto *binding = hotkeys->findByAction(action_id);
  if (!binding) {
    return label;
  }
  const std::string key = Services::HotkeyRegistry::formatShortcut(*binding);
  if (key.empty()) {
    return label;
  }
  const auto res = std::format_to_n(buf.data(), N - 1, "{} ({})", label, key);
  *res.out = '\0';
  return buf.data();
}

} // namespace

BrushesPanel::BrushesPanel(Brushes::BrushController *controller,
                           PaletteWindowManager *paletteManager,
                           const Services::HotkeyRegistry *hotkeys,
                           Core::ICanvasModeService *modeCoordinator)
    : controller_(controller), palette_manager_(paletteManager),
      hotkeys_(hotkeys), mode_coordinator_(modeCoordinator) {}

void BrushesPanel::renderToolButtons() {
  const Core::CanvasBaseTool active_tool =
      controller_ ? controller_->getActiveTool() : Core::CanvasBaseTool::Select;
  const bool has_usable_brush =
      controller_ && controller_->getSelectedBrush() != nullptr;

  std::array<char, 128> tip_buf{};
  const char *select_tip = formatTooltipWithShortcut(
      tip_buf, "Select tool - select, move, box, lasso, Magic Wand (Tab)",
      hotkeys_, Domain::Actions::BRUSH_TOGGLE_SELECTION_TOOL);
  Utils::RenderToggleButton(
      ICON_FA_ARROW_POINTER, active_tool == Core::CanvasBaseTool::Select,
      select_tip,
      [this]() {
        if (mode_coordinator_) {
          mode_coordinator_->setBaseTool(Core::CanvasBaseTool::Select);
        }
      },
      " Select");

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_PEN_TO_SQUARE, active_tool == Core::CanvasBaseTool::Paint,
      "Paint tool - draw with the active brush",
      [this]() {
        if (mode_coordinator_) {
          mode_coordinator_->setBaseTool(Core::CanvasBaseTool::Paint);
        }
      },
      " Paint", has_usable_brush, "Select a brush first to Paint");

  ImGui::SameLine();

  const char *bucket_tip = formatTooltipWithShortcut(
      tip_buf,
      "Bucket Fill / Material Swap - toggle or hold (configured in Preferences)",
      hotkeys_, Domain::Actions::FLOOD_FILL_GROUND);
  Utils::RenderToggleButton(
      ICON_FA_FILL_DRIP, active_tool == Core::CanvasBaseTool::Bucket,
      bucket_tip,
      [this]() {
        if (mode_coordinator_) {
          mode_coordinator_->toggleBucketMode(false);
        }
      },
      " Bucket", has_usable_brush, "Select a brush first to use Bucket Fill");
}

void BrushesPanel::renderBrushButtons() {
  std::array<char, 128> tip_buf{};
  const bool splitSpawns = controller_ && controller_->mapUsesSplitSpawns();
  size_t rendered = 0;
  for (size_t i = 0; i < kBuiltinToolDescriptors.size(); ++i) {
    const auto &desc = kBuiltinToolDescriptors[i];
    if (!isBuiltinToolVisible(controller_, desc.kind)) {
      continue;
    }
    if (rendered > 0) {
      ImGui::SameLine();
    }
    ++rendered;
    ImGui::PushID(static_cast<int>(i));
    const char *base_tip =
        (splitSpawns && desc.kind == BuiltinToolKind::Spawn)
            ? "Place monster spawn points"
            : desc.ribbon_tooltip;
    const char *tip_cstr =
        desc.hotkey_action
            ? formatTooltipWithShortcut(tip_buf, base_tip, hotkeys_,
                                        desc.hotkey_action)
            : base_tip;
    const bool active = isRibbonBrushActive(controller_, desc.kind);
    Utils::RenderToggleButton(
        desc.ribbon_icon, active, tip_cstr,
        [this, desc]() {
          if (auto *builtin = resolveBuiltinToolBrush(controller_, desc.kind);
              builtin && mode_coordinator_) {
            mode_coordinator_->activateBrush(
                builtin, Core::BrushActivationReason::UserPick);
          }
          if (desc.palette_target && palette_manager_ &&
              needsTargetPaletteFocus(controller_, desc.kind)) {
            palette_manager_->showOrFocusPalette(desc.palette_target);
          }
        },
        desc.ribbon_label);
    ImGui::PopID();
  }
}

void BrushesPanel::Render() {
  renderToolButtons();
  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();
  renderBrushButtons();
}

} // namespace MapEditor::UI::Ribbon
