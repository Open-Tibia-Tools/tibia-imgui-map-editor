#include "BrushSettingsPanel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <string>

#include "IconsFontAwesome6.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Services/BrushSettingsService.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "UI/Helpers/BrushToolOptionsModel.h"

namespace MapEditor::UI::Panels {

namespace {

enum class MainToolKind : uint8_t {
  OptionalBorder,
  Eraser,
  ProtectionZone,
  NoPvp,
  NoLogout,
  PvpZone,
  NormalDoor,
  LockedDoor,
  MagicDoor,
  QuestDoor,
  NormalAltDoor,
  HatchWindow,
  Window,
  Archway,
};

struct MainToolDescriptor {
  MainToolKind kind;
  const char *iconName;
  const char *buttonId;
  const char *tooltip;
};

constexpr std::array<MainToolDescriptor, 14> kMainToolDescriptors{{
    {MainToolKind::OptionalBorder, "optional_border", "##optional_border", "Optional Border"},
    {MainToolKind::Eraser, "eraser", "##eraser", "Eraser"},
    {MainToolKind::ProtectionZone, "protection_zone", "##protection_zone", "Protection Zone"},
    {MainToolKind::NoPvp, "no_pvp", "##no_pvp", "No PvP Zone"},
    {MainToolKind::NoLogout, "no_logout", "##no_logout", "No Logout Zone"},
    {MainToolKind::PvpZone, "pvp_zone", "##pvp_zone", "PvP Zone"},
    {MainToolKind::NormalDoor, "door_normal", "##door_normal", "Normal Door"},
    {MainToolKind::LockedDoor, "door_locked", "##door_locked", "Locked Door"},
    {MainToolKind::MagicDoor, "door_magic", "##door_magic", "Magic Door"},
    {MainToolKind::QuestDoor, "door_quest", "##door_quest", "Quest Door"},
    {MainToolKind::NormalAltDoor, "door_normal_alt", "##door_normal_alt", "Normal Alt Door"},
    {MainToolKind::HatchWindow, "window_hatch", "##window_hatch", "Hatch Window"},
    {MainToolKind::Window, "window_normal", "##window_normal", "Window"},
    {MainToolKind::Archway, "door_archway", "##door_archway", "Archway"},
}};

[[nodiscard]] Brushes::IBrush *
resolveMainToolBrush(Brushes::BrushController &controller,
                     MainToolKind kind) noexcept {
  switch (kind) {
  case MainToolKind::OptionalBorder: return controller.getOptionalBorderBrush();
  case MainToolKind::Eraser:         return controller.getEraserBrush();
  case MainToolKind::ProtectionZone: return controller.getPZBrush();
  case MainToolKind::NoPvp:          return controller.getNoPvpBrush();
  case MainToolKind::NoLogout:       return controller.getNoLogoutBrush();
  case MainToolKind::PvpZone:        return controller.getPvpZoneBrush();
  case MainToolKind::NormalDoor:     return controller.getNormalDoorBrush();
  case MainToolKind::LockedDoor:     return controller.getLockedDoorBrush();
  case MainToolKind::MagicDoor:      return controller.getMagicDoorBrush();
  case MainToolKind::QuestDoor:      return controller.getQuestDoorBrush();
  case MainToolKind::NormalAltDoor:  return controller.getNormalAltDoorBrush();
  case MainToolKind::HatchWindow:    return controller.getHatchWindowBrush();
  case MainToolKind::Window:         return controller.getWindowBrush();
  case MainToolKind::Archway:        return controller.getArchwayBrush();
  }
  return nullptr;
}

void pushToolButtonColors(bool isSelected) {
  if (isSelected) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          ImVec4(1.0f, 1.0f, 1.0f, 0.15f));
  }
}

void centerToolButtonInCell(float buttonSize) {
  const float cellWidth = ImGui::GetContentRegionAvail().x;
  if (cellWidth > buttonSize) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         (cellWidth - buttonSize) * 0.5f);
  }
}

} // namespace

BrushSettingsPanel::BrushSettingsPanel(Services::BrushSettingsService *brushService,
                                       Brushes::BrushController *brushController,
                                       Brushes::BrushRegistry *brushRegistry,
                                       UI::IconTextureCache *iconCache)
    : service_(brushService), controller_(brushController),
      registry_(brushRegistry), iconCache_(iconCache) {}

void BrushSettingsPanel::render(bool *p_visible) {
  if (p_visible && !*p_visible) {
    return;
  }

  // Stable ImGui ID is BrushSettings, displayed title is "Brush settings"
  if (ImGui::Begin("Brush settings###BrushSettings", p_visible)) {
    if (controller_ && service_) {
      renderMainTools();
      if (BrushToolOptionsModel::hasBrushSizeControls(
              controller_->getCurrentBrush())) {
        ImGui::Separator();
        renderSize();
      }
      ImGui::Separator();
      renderOther();
      if (BrushToolOptionsModel::hasExperimentalAutoborderControls(
              controller_->getCurrentBrush())) {
        ImGui::Separator();
        renderExperimental();
      }
    }
  }
  ImGui::End();
}

void BrushSettingsPanel::renderCreatureToolButtons(
    const Brushes::IBrush *activeBrush, float buttonSize) {
  if (!ImGui::BeginTable("CreatureToolsGrid", 2,
                         ImGuiTableFlags_SizingStretchSame)) {
    return;
  }
  ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

  auto resolveIcon = [this](const char *iconName) {
    return iconCache_ ? iconCache_->getIcon(iconName)
                      : UI::IconTextureCache::IconInfo{};
  };

  ImGui::TableNextColumn();
  centerToolButtonInCell(buttonSize);
  const bool isCreatureSelected =
      activeBrush && activeBrush->getType() == Brushes::BrushType::Creature;
  const auto creatureIcon = resolveIcon("place_creature");
  pushToolButtonColors(isCreatureSelected);
  ImGui::PushID("place_creature_btn");
  const bool clickedCreature =
      creatureIcon.textureId != ImTextureID{}
          ? ImGui::ImageButton("##creature", creatureIcon.textureId,
                               ImVec2(buttonSize, buttonSize))
          : ImGui::Button(ICON_FA_DRAGON "##creature",
                          ImVec2(buttonSize, buttonSize));
  if (clickedCreature) {
    selectCreatureTool();
  }
  ImGui::SetItemTooltip("Place Creature");
  ImGui::PopStyleColor(3);
  ImGui::PopID();

  ImGui::TableNextColumn();
  centerToolButtonInCell(buttonSize);
  const bool isSpawnSelected =
      activeBrush && activeBrush->getType() == Brushes::BrushType::Spawn;
  const auto spawnIcon = resolveIcon("place_spawn");
  pushToolButtonColors(isSpawnSelected);
  ImGui::PushID("place_spawn_btn");
  const bool clickedSpawn =
      spawnIcon.textureId != ImTextureID{}
          ? ImGui::ImageButton("##spawn", spawnIcon.textureId,
                               ImVec2(buttonSize, buttonSize))
          : ImGui::Button(ICON_FA_BULLSEYE "##spawn",
                          ImVec2(buttonSize, buttonSize));
  if (clickedSpawn && modeCoordinator_) {
    modeCoordinator_->activateBrush(controller_->getSpawnBrush(),
                                    Core::BrushActivationReason::UserPick);
  }
  ImGui::SetItemTooltip("Place Spawn");
  ImGui::PopStyleColor(3);
  ImGui::PopID();

  ImGui::EndTable();
}

void BrushSettingsPanel::renderStandardToolGrid(float buttonSize) {
  int totalTools = 0;
  for (const auto &tool : kMainToolDescriptors) {
    if (resolveMainToolBrush(*controller_, tool.kind) != nullptr) {
      ++totalTools;
    }
  }
  if (totalTools == 0) {
    return;
  }

  const float colWidth = buttonSize + ImGui::GetStyle().ItemSpacing.x;
  const float windowWidth = ImGui::GetContentRegionAvail().x;
  const int cols = std::clamp(
      static_cast<int>(std::floor(windowWidth / colWidth)), 1, totalTools);

  if (!ImGui::BeginTable("MainToolsGrid", cols,
                         ImGuiTableFlags_SizingStretchSame |
                             ImGuiTableFlags_NoKeepColumnsVisible)) {
    return;
  }
  for (int i = 0; i < cols; ++i) {
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
  }

  for (const auto &tool : kMainToolDescriptors) {
    Brushes::IBrush *brush = resolveMainToolBrush(*controller_, tool.kind);
    if (!brush) {
      continue;
    }

    ImGui::TableNextColumn();
    centerToolButtonInCell(buttonSize);

    const bool isSelected = controller_->isCurrentBrush(brush);
    const auto icon = iconCache_ ? iconCache_->getIcon(tool.iconName)
                                 : UI::IconTextureCache::IconInfo{};
    pushToolButtonColors(isSelected);
    ImGui::PushID(tool.iconName);

    if (icon.textureId != ImTextureID{}) {
      if (ImGui::ImageButton(tool.buttonId, icon.textureId,
                             ImVec2(buttonSize, buttonSize)) &&
          modeCoordinator_) {
        modeCoordinator_->activateBrush(brush,
                                        Core::BrushActivationReason::UserPick);
      }
    } else {
      const ImVec2 bMin = ImGui::GetCursorScreenPos();
      if (ImGui::Button(tool.buttonId, ImVec2(buttonSize, buttonSize)) &&
          modeCoordinator_) {
        modeCoordinator_->activateBrush(brush,
                                        Core::BrushActivationReason::UserPick);
      }
      const auto ind = Utils::resolveBrushIndicator(brush, nullptr, nullptr);
      if (ind != Core::TileIndicatorType::None) {
        drawTileIndicator(ImGui::GetWindowDrawList(), ind, bMin,
                          ImVec2(bMin.x + buttonSize, bMin.y + buttonSize));
      }
    }
    ImGui::SetItemTooltip("%s", tool.tooltip);

    ImGui::PopStyleColor(3);
    ImGui::PopID();
  }
  ImGui::EndTable();
}

void BrushSettingsPanel::renderMainTools() {
  if (!controller_) {
    return;
  }
  if (!ImGui::CollapsingHeader("Main tools", ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  const auto *activeBrush = controller_->getCurrentBrush();
  if (const auto *creatureBrush =
          dynamic_cast<const Brushes::CreatureBrush *>(activeBrush)) {
    const std::string &name = creatureBrush->getName();
    const bool isNpc = creatureBrush->isNpc();
    if (lastCreatureBrushName_ != name || lastCreatureBrushIsNpc_ != isNpc) {
      lastCreatureBrushName_ = name;
      lastCreatureBrushIsNpc_ = isNpc;
    }
  }

  constexpr float kButtonSize = 34.0f;
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);

  if (BrushToolOptionsModel::isCreatureToolMode(activeBrush)) {
    renderCreatureToolButtons(activeBrush, kButtonSize);
  } else {
    renderStandardToolGrid(kButtonSize);
  }

  ImGui::PopStyleVar(2);
}

void BrushSettingsPanel::selectCreatureTool() {
  if (!registry_ || !controller_ || !modeCoordinator_) {
    return;
  }
  auto activate = [this](Brushes::IBrush *brush) {
    modeCoordinator_->activateBrush(brush,
                                    Core::BrushActivationReason::UserPick);
  };
  if (!lastCreatureBrushName_.empty()) {
    if (auto *brush = registry_->getBrushForCreature(lastCreatureBrushName_,
                                                     lastCreatureBrushIsNpc_)) {
      activate(brush);
      return;
    }
    lastCreatureBrushName_.clear();
  }
  // Search the registry for any CreatureBrush to use as default
  for (auto *brush : registry_->getAllBrushes()) {
    if (auto *creatureBrush = dynamic_cast<Brushes::CreatureBrush *>(brush)) {
      lastCreatureBrushName_ = creatureBrush->getName();
      lastCreatureBrushIsNpc_ = creatureBrush->isNpc();
      activate(creatureBrush);
      break;
    }
  }
}

} // namespace MapEditor::UI::Panels
