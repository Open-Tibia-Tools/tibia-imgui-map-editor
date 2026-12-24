#include "BrushesPanel.h"
#include "Core/CanvasToolTypes.h"
#include "Domain/HotkeyActionIds.h"
#include "Services/HotkeyRegistry.h"
#include "Brushes/BrushController.h"
#include "IconsFontAwesome6.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <algorithm>
#include <cstdio>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor {
namespace UI {
namespace Ribbon {

namespace {

[[nodiscard]] int resolveSelectedBrushId(
    Brushes::BrushController *controller) {
  if (!controller) {
    return -1;
  }

  if (controller->isCurrentBrush(controller->getSpawnBrush())) {
    return 2;
  }
  if (controller->isCurrentBrush(controller->getPZBrush())) {
    return 3;
  }
  if (controller->isCurrentBrush(controller->getNoPvpBrush())) {
    return 4;
  }
  if (controller->isCurrentBrush(controller->getNoLogoutBrush())) {
    return 5;
  }
  if (controller->isCurrentBrush(controller->getPvpZoneBrush())) {
    return 6;
  }
  if (controller->isCurrentBrush(controller->getEraserBrush())) {
    return 7;
  }
  if (controller->isCurrentBrush(controller->getHouseBrush())) {
    return 8;
  }
  if (controller->isCurrentBrush(controller->getWaypointBrush())) {
    return 9;
  }
  if (controller->isCurrentBrush(controller->getHouseExitBrush())) {
    return 10;
  }
  if (controller->isCurrentBrush(controller->getOptionalBorderBrush())) {
    return 11;
  }
  if (controller->isCurrentBrush(controller->getNormalDoorBrush())) {
    return 12;
  }
  if (controller->isCurrentBrush(controller->getLockedDoorBrush())) {
    return 13;
  }
  if (controller->isCurrentBrush(controller->getQuestDoorBrush())) {
    return 14;
  }
  if (controller->isCurrentBrush(controller->getMagicDoorBrush())) {
    return 15;
  }
  if (controller->isCurrentBrush(controller->getArchwayBrush())) {
    return 16;
  }
  if (controller->isCurrentBrush(controller->getWindowBrush())) {
    return 17;
  }
  if (controller->isCurrentBrush(controller->getHatchWindowBrush())) {
    return 19;
  }
  if (controller->isCurrentBrush(controller->getNormalAltDoorBrush())) {
    return 18;
  }

  const auto *currentBrush = controller->getCurrentBrush();
  if (!currentBrush) {
    return -1;
  }

  switch (currentBrush->getType()) {
  case Brushes::BrushType::Ground:
    return 0;
  case Brushes::BrushType::Raw:
    return 1;
  default:
    return -1;
  }
}

} // namespace

BrushesPanel::BrushesPanel(Brushes::BrushController *controller,
                           PaletteWindowManager *paletteManager,
                           const Services::HotkeyRegistry *hotkeys)
    : controller_(controller), palette_manager_(paletteManager),
      hotkeys_(hotkeys) {}

namespace {
std::string withShortcut(const char *label,
                         const Services::HotkeyRegistry *hotkeys,
                         const char *actionId) {
  if (!hotkeys || !actionId) {
    return label;
  }
  const auto *binding = hotkeys->findByAction(actionId);
  if (!binding) {
    return label;
  }
  const std::string key = Services::HotkeyRegistry::formatShortcut(*binding);
  if (key.empty()) {
    return label;
  }
  return std::string(label) + " (" + key + ")";
}
} // namespace

void BrushesPanel::Render() {
  selected_brush_ = resolveSelectedBrushId(controller_);
  const Core::CanvasBaseTool active_tool =
      controller_ ? controller_->getActiveTool() : Core::CanvasBaseTool::Select;
  const bool has_usable_brush =
      controller_ && (controller_->hasBrush() || controller_->canRestoreLastBrush());

  const std::string selectTip = withShortcut(
      "Select tool - select, move, box, lasso, Magic Wand (Tab)", hotkeys_,
      "BRUSH_TOGGLE_SELECTION_TOOL");
  Utils::RenderToggleButton(
      ICON_FA_ARROW_POINTER, active_tool == Core::CanvasBaseTool::Select,
      selectTip.c_str(),
      [this]() {
        if (controller_) {
          controller_->setActiveTool(Core::CanvasBaseTool::Select);
        }
      },
      " Select");

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_PEN_TO_SQUARE, active_tool == Core::CanvasBaseTool::Paint,
      "Paint tool - draw with the active brush",
      [this]() {
        if (controller_) {
          controller_->setActiveTool(Core::CanvasBaseTool::Paint);
        }
      },
      " Paint", has_usable_brush, "Select a brush first to Paint");

  ImGui::SameLine();

  const std::string bucketTip = withShortcut(
      "Bucket Fill / Material Swap - toggle or hold (configured in Preferences)",
      hotkeys_, "FLOOD_FILL_GROUND");
  Utils::RenderToggleButton(
      ICON_FA_FILL_DRIP, active_tool == Core::CanvasBaseTool::Bucket,
      bucketTip.c_str(),
      [this]() {
        if (controller_) {
          if (controller_->isBucketModeActive()) {
            controller_->cancelBucketMode();
          } else {
            controller_->setActiveTool(Core::CanvasBaseTool::Bucket);
          }
        }
      },
      " Bucket", has_usable_brush, "Select a brush first to use Bucket Fill");

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_PAINTBRUSH, selected_brush_ == 0, "Paint ground tiles",
      [this]() {
        selected_brush_ = 0;
        if (palette_manager_) {
          palette_manager_->showOrFocusPalette("Terrain");
        }
      },
      " Ground");

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_PEN, selected_brush_ == 1, "Paint raw items (walls, objects)",
      [this]() {
        selected_brush_ = 1;
        if (palette_manager_) {
          palette_manager_->showOrFocusPalette("Raw");
        }
      },
      " Raw");

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_LOCATION_DOT, selected_brush_ == 2, "Place spawn points",
      [this]() {
        selected_brush_ = 2;
        if (controller_) {
          controller_->activateSpawnBrush();
        }
      },
      " Spawn");

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_SHIELD_HALVED, selected_brush_ == 3, "Protection Zone flag (PZ)",
      [this]() {
        selected_brush_ = 3;
        if (controller_) {
          controller_->activatePZBrush();
        }
      },
      " PZ");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_HAND, selected_brush_ == 4, "No PvP Zone flag",
      [this]() {
        selected_brush_ = 4;
        if (controller_) {
          controller_->activateNoPvpBrush();
        }
      },
      " NoPvP");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_DOOR_CLOSED, selected_brush_ == 5, "No Logout Zone flag",
      [this]() {
        selected_brush_ = 5;
        if (controller_) {
          controller_->activateNoLogoutBrush();
        }
      },
      " NoLog");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_SKULL, selected_brush_ == 6, "PvP Zone flag",
      [this]() {
        selected_brush_ = 6;
        if (controller_) {
          controller_->activatePvpZoneBrush();
        }
      },
      " PvP");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_ERASER, selected_brush_ == 7,
      "Eraser - remove items from tiles",
      [this]() {
        selected_brush_ = 7;
        if (controller_) {
          controller_->activateEraserBrush();
        }
      },
      " Eraser");
  ImGui::SameLine();

  const std::string houseTip = withShortcut(
      "House - assign tiles to houses", hotkeys_, Domain::Actions::PALETTE_HOUSE);
  Utils::RenderToggleButton(
      ICON_FA_HOUSE, selected_brush_ == 8, houseTip.c_str(),
      [this]() {
        selected_brush_ = 8;
        if (controller_) {
          controller_->activateHouseBrush();
          if (palette_manager_ && controller_->getHouseBrush() &&
              controller_->getHouseBrush()->getHouseId() == 0) {
            palette_manager_->showOrFocusPalette("hardcoded:house");
          }
        }
      },
      " House");
  ImGui::SameLine();

  const std::string wpTip =
      withShortcut("Waypoint - place navigation waypoints", hotkeys_,
                   Domain::Actions::PALETTE_WAYPOINT);
  Utils::RenderToggleButton(
      ICON_FA_LOCATION_PIN, selected_brush_ == 9, wpTip.c_str(),
      [this]() {
        selected_brush_ = 9;
        if (controller_) {
          controller_->activateWaypointBrush();
          if (palette_manager_ && controller_->getWaypointBrush() &&
              controller_->getWaypointBrush()->getWaypointName().empty()) {
            palette_manager_->showOrFocusPalette("hardcoded:waypoint");
          }
        }
      },
      " Waypoint");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_RIGHT_FROM_BRACKET, selected_brush_ == 10,
      "House exit - set the selected house entrance tile",
      [this]() {
        selected_brush_ = 10;
        if (controller_) {
          controller_->activateHouseExitBrush();
          if (palette_manager_ && controller_->getHouseExitBrush() &&
              controller_->getHouseExitBrush()->getHouseId() == 0) {
            palette_manager_->showOrFocusPalette("hardcoded:house");
          }
        }
      },
      " Exit");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_BORDER_ALL, selected_brush_ == 11,
      "Optional border tool for grounds with optional overlays",
      [this]() {
        selected_brush_ = 11;
        if (controller_) {
          controller_->activateOptionalBorderBrush();
        }
      },
      " Opt");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_DOOR_OPEN, selected_brush_ == 12, "Normal door brush",
      [this]() {
        selected_brush_ = 12;
        if (controller_) {
          controller_->activateNormalDoorBrush();
        }
      },
      " Door");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_DOOR_OPEN, selected_brush_ == 18, "Normal Alt door brush",
      [this]() {
        selected_brush_ = 18;
        if (controller_) {
          controller_->activateNormalAltDoorBrush();
        }
      },
      " Alt");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_KEY, selected_brush_ == 13, "Locked door brush",
      [this]() {
        selected_brush_ = 13;
        if (controller_) {
          controller_->activateLockedDoorBrush();
        }
      },
      " Locked");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_SCROLL, selected_brush_ == 14, "Quest door brush",
      [this]() {
        selected_brush_ = 14;
        if (controller_) {
          controller_->activateQuestDoorBrush();
        }
      },
      " Quest");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_WAND_MAGIC_SPARKLES, selected_brush_ == 15, "Magic door brush",
      [this]() {
        selected_brush_ = 15;
        if (controller_) {
          controller_->activateMagicDoorBrush();
        }
      },
      " Magic");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_ARCHWAY, selected_brush_ == 16, "Archway brush",
      [this]() {
        selected_brush_ = 16;
        if (controller_) {
          controller_->activateArchwayBrush();
        }
      },
      " Arch");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_WINDOW_MAXIMIZE, selected_brush_ == 17, "Window brush",
      [this]() {
        selected_brush_ = 17;
        if (controller_) {
          controller_->activateWindowBrush();
        }
      },
      " Window");
  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_WINDOW_RESTORE, selected_brush_ == 19, "Hatch window brush",
      [this]() {
        selected_brush_ = 19;
        if (controller_) {
          controller_->activateHatchWindowBrush();
        }
      },
      " Hatch");
}

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
