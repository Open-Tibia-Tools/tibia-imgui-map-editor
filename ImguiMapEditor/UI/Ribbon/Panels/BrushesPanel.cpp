#include "BrushesPanel.h"

#include "Brushes/BrushController.h"
#include "Core/CanvasToolTypes.h"
#include "Core/ICanvasModeService.h"
#include "Domain/HotkeyActionIds.h"
#include "IconsFontAwesome6.h"
#include "Services/HotkeyRegistry.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <array>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Ribbon {

namespace {

enum class RibbonBrushKind : uint8_t {
  PaletteGround,
  PaletteRaw,
  Spawn,
  ProtectionZone,
  NoPvp,
  NoLogout,
  PvpZone,
  Eraser,
  House,
  Waypoint,
  HouseExit,
  OptionalBorder,
  DoorNormal,
  DoorNormalAlt,
  DoorLocked,
  DoorQuest,
  DoorMagic,
  DoorArchway,
  DoorWindow,
  DoorHatchWindow,
};

struct RibbonBrushDescriptor {
  RibbonBrushKind kind;
  const char *icon;
  const char *label;
  const char *tooltip;
  const char *hotkey_action = nullptr;
  const char *palette_target = nullptr;
};

constexpr std::array<RibbonBrushDescriptor, 20> kRibbonBrushes = {{
    {RibbonBrushKind::PaletteGround, ICON_FA_PAINTBRUSH, " Ground",
     "Paint ground tiles", nullptr, "Terrain"},
    {RibbonBrushKind::PaletteRaw, ICON_FA_PEN, " Raw",
     "Paint raw items (walls, objects)", nullptr, "Raw"},
    {RibbonBrushKind::Spawn, ICON_FA_LOCATION_DOT, " Spawn",
     "Place spawn points"},
    {RibbonBrushKind::ProtectionZone, ICON_FA_SHIELD_HALVED, " PZ",
     "Protection Zone flag (PZ)"},
    {RibbonBrushKind::NoPvp, ICON_FA_HAND, " NoPvP", "No PvP Zone flag"},
    {RibbonBrushKind::NoLogout, ICON_FA_DOOR_CLOSED, " NoLog",
     "No Logout Zone flag"},
    {RibbonBrushKind::PvpZone, ICON_FA_SKULL, " PvP", "PvP Zone flag"},
    {RibbonBrushKind::Eraser, ICON_FA_ERASER, " Eraser",
     "Eraser - remove items from tiles"},
    {RibbonBrushKind::House, ICON_FA_HOUSE, " House",
     "House - assign tiles to houses", Domain::Actions::PALETTE_HOUSE,
     "hardcoded:house"},
    {RibbonBrushKind::Waypoint, ICON_FA_LOCATION_PIN, " Waypoint",
     "Waypoint - place navigation waypoints", Domain::Actions::PALETTE_WAYPOINT,
     "hardcoded:waypoint"},
    {RibbonBrushKind::HouseExit, ICON_FA_RIGHT_FROM_BRACKET, " Exit",
     "House exit - set the selected house entrance tile", nullptr,
     "hardcoded:house"},
    {RibbonBrushKind::OptionalBorder, ICON_FA_BORDER_ALL, " Opt",
     "Optional border tool for grounds with optional overlays"},
    {RibbonBrushKind::DoorNormal, ICON_FA_DOOR_OPEN, " Door",
     "Normal door brush"},
    {RibbonBrushKind::DoorNormalAlt, ICON_FA_DOOR_OPEN, " Alt",
     "Normal Alt door brush"},
    {RibbonBrushKind::DoorLocked, ICON_FA_KEY, " Locked", "Locked door brush"},
    {RibbonBrushKind::DoorQuest, ICON_FA_SCROLL, " Quest", "Quest door brush"},
    {RibbonBrushKind::DoorMagic, ICON_FA_WAND_MAGIC_SPARKLES, " Magic",
     "Magic door brush"},
    {RibbonBrushKind::DoorArchway, ICON_FA_ARCHWAY, " Arch", "Archway brush"},
    {RibbonBrushKind::DoorWindow, ICON_FA_WINDOW_MAXIMIZE, " Window",
     "Window brush"},
    {RibbonBrushKind::DoorHatchWindow, ICON_FA_WINDOW_RESTORE, " Hatch",
     "Hatch window brush"},
}};

[[nodiscard]] Brushes::IBrush *resolveBuiltinBrush(
    Brushes::BrushController *controller, RibbonBrushKind kind) {
  if (!controller) {
    return nullptr;
  }
  switch (kind) {
  case RibbonBrushKind::Spawn: return controller->getSpawnBrush();
  case RibbonBrushKind::ProtectionZone: return controller->getPZBrush();
  case RibbonBrushKind::NoPvp: return controller->getNoPvpBrush();
  case RibbonBrushKind::NoLogout: return controller->getNoLogoutBrush();
  case RibbonBrushKind::PvpZone: return controller->getPvpZoneBrush();
  case RibbonBrushKind::Eraser: return controller->getEraserBrush();
  case RibbonBrushKind::House: return controller->getHouseBrush();
  case RibbonBrushKind::Waypoint: return controller->getWaypointBrush();
  case RibbonBrushKind::HouseExit: return controller->getHouseExitBrush();
  case RibbonBrushKind::OptionalBorder:
    return controller->getOptionalBorderBrush();
  case RibbonBrushKind::DoorNormal: return controller->getNormalDoorBrush();
  case RibbonBrushKind::DoorNormalAlt:
    return controller->getNormalAltDoorBrush();
  case RibbonBrushKind::DoorLocked: return controller->getLockedDoorBrush();
  case RibbonBrushKind::DoorQuest: return controller->getQuestDoorBrush();
  case RibbonBrushKind::DoorMagic: return controller->getMagicDoorBrush();
  case RibbonBrushKind::DoorArchway: return controller->getArchwayBrush();
  case RibbonBrushKind::DoorWindow: return controller->getWindowBrush();
  case RibbonBrushKind::DoorHatchWindow:
    return controller->getHatchWindowBrush();
  case RibbonBrushKind::PaletteGround:
  case RibbonBrushKind::PaletteRaw:
    return nullptr;
  }
  return nullptr;
}

[[nodiscard]] bool isRibbonBrushActive(Brushes::BrushController *controller,
                                       RibbonBrushKind kind) {
  if (!controller) {
    return false;
  }
  if (auto *builtin = resolveBuiltinBrush(controller, kind)) {
    return controller->isCurrentBrush(builtin);
  }
  const auto *current = controller->getCurrentBrush();
  if (!current) {
    return false;
  }
  if (kind == RibbonBrushKind::PaletteGround) {
    return current->getType() == Brushes::BrushType::Ground;
  }
  if (kind == RibbonBrushKind::PaletteRaw) {
    return current->getType() == Brushes::BrushType::Raw;
  }
  return false;
}

[[nodiscard]] bool needsTargetPaletteFocus(Brushes::BrushController *controller,
                                           RibbonBrushKind kind) {
  if (!controller) {
    return false;
  }
  switch (kind) {
  case RibbonBrushKind::PaletteGround:
  case RibbonBrushKind::PaletteRaw:
    return true;
  case RibbonBrushKind::House:
    return controller->getHouseBrush() &&
           controller->getHouseBrush()->getHouseId() == 0;
  case RibbonBrushKind::HouseExit:
    return controller->getHouseExitBrush() &&
           controller->getHouseExitBrush()->getHouseId() == 0;
  case RibbonBrushKind::Waypoint:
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
  for (size_t i = 0; i < kRibbonBrushes.size(); ++i) {
    const auto &desc = kRibbonBrushes[i];
    if (i > 0) {
      ImGui::SameLine();
    }
    ImGui::PushID(static_cast<int>(i));
    const char *tip_cstr =
        desc.hotkey_action
            ? formatTooltipWithShortcut(tip_buf, desc.tooltip, hotkeys_,
                                        desc.hotkey_action)
            : desc.tooltip;
    const bool active = isRibbonBrushActive(controller_, desc.kind);
    Utils::RenderToggleButton(
        desc.icon, active, tip_cstr,
        [this, desc]() {
          if (auto *builtin = resolveBuiltinBrush(controller_, desc.kind);
              builtin && mode_coordinator_) {
            mode_coordinator_->activateBrush(
                builtin, Core::BrushActivationReason::UserPick);
          }
          if (desc.palette_target && palette_manager_ &&
              needsTargetPaletteFocus(controller_, desc.kind)) {
            palette_manager_->showOrFocusPalette(desc.palette_target);
          }
        },
        desc.label);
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
