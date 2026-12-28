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
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Helpers/BuiltinToolDescriptors.h"

namespace MapEditor::UI::Panels {

namespace {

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
  const bool showNpcSpawn = controller_ && controller_->mapUsesSplitSpawns();
  const int numCols = showNpcSpawn ? 3 : 2;
  if (!ImGui::BeginTable("CreatureToolsGrid", numCols,
                         ImGuiTableFlags_SizingStretchSame |
                             ImGuiTableFlags_NoKeepColumnsVisible)) {
    return;
  }
  for (int c = 0; c < numCols; ++c) {
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
  }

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
      creatureIcon.texture.isValid()
          ? ImGui::ImageButton("##creature",
                               UI::toImTextureId(creatureIcon.texture),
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
      controller_ && controller_->isCurrentBrush(controller_->getSpawnBrush());
  const auto spawnIcon = resolveIcon("place_spawn");
  pushToolButtonColors(isSpawnSelected);
  ImGui::PushID("place_spawn_btn");
  const ImVec2 spawnMin = ImGui::GetCursorScreenPos();
  const bool clickedSpawn =
      spawnIcon.texture.isValid()
          ? ImGui::ImageButton("##spawn", UI::toImTextureId(spawnIcon.texture),
                               ImVec2(buttonSize, buttonSize))
          : ImGui::Button("##spawn", ImVec2(buttonSize, buttonSize));
  if (!spawnIcon.texture.isValid()) {
    drawTileIndicator(ImGui::GetWindowDrawList(), Core::TileIndicatorType::Spawn,
                      spawnMin,
                      ImVec2(spawnMin.x + buttonSize, spawnMin.y + buttonSize));
  }
  if (clickedSpawn && modeCoordinator_) {
    modeCoordinator_->activateBrush(controller_->getSpawnBrush(),
                                    Core::BrushActivationReason::UserPick);
  }
  ImGui::SetItemTooltip("%s",
                        showNpcSpawn ? "Place Monster Spawn" : "Place Spawn");
  ImGui::PopStyleColor(3);
  ImGui::PopID();

  if (showNpcSpawn) {
    ImGui::TableNextColumn();
    centerToolButtonInCell(buttonSize);
    const bool isNpcSpawnSelected =
        controller_->isCurrentBrush(controller_->getNpcSpawnBrush());
    const auto npcSpawnIcon = resolveIcon("place_npc_spawn");
    pushToolButtonColors(isNpcSpawnSelected);
    ImGui::PushID("place_npc_spawn_btn");
    const ImVec2 npcMin = ImGui::GetCursorScreenPos();
    const bool clickedNpcSpawn =
        npcSpawnIcon.texture.isValid()
            ? ImGui::ImageButton("##npc_spawn",
                                 UI::toImTextureId(npcSpawnIcon.texture),
                                 ImVec2(buttonSize, buttonSize))
            : ImGui::Button("##npc_spawn", ImVec2(buttonSize, buttonSize));
    if (!npcSpawnIcon.texture.isValid()) {
      drawTileIndicator(
          ImGui::GetWindowDrawList(), Core::TileIndicatorType::NpcSpawn, npcMin,
          ImVec2(npcMin.x + buttonSize, npcMin.y + buttonSize));
    }
    if (clickedNpcSpawn && modeCoordinator_) {
      modeCoordinator_->activateBrush(controller_->getNpcSpawnBrush(),
                                      Core::BrushActivationReason::UserPick);
    }
    ImGui::SetItemTooltip("Place NPC Spawn");
    ImGui::PopStyleColor(3);
    ImGui::PopID();
  }

  ImGui::EndTable();
}

void BrushSettingsPanel::renderStandardToolGrid(float buttonSize) {
  int totalTools = 0;
  for (const BuiltinToolKind kind : kSettingsStandardToolOrder) {
    if (resolveBuiltinToolBrush(controller_, kind) != nullptr) {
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

  for (const BuiltinToolKind kind : kSettingsStandardToolOrder) {
    const BuiltinToolDescriptor *tool = findBuiltinToolDescriptor(kind);
    Brushes::IBrush *brush = resolveBuiltinToolBrush(controller_, kind);
    if (!tool || !tool->settings_icon_name || !tool->settings_button_id ||
        !brush) {
      continue;
    }

    ImGui::TableNextColumn();
    centerToolButtonInCell(buttonSize);

    const bool isSelected = controller_->isCurrentBrush(brush);
    const auto icon = iconCache_ ? iconCache_->getIcon(tool->settings_icon_name)
                                 : UI::IconTextureCache::IconInfo{};
    pushToolButtonColors(isSelected);
    ImGui::PushID(tool->settings_icon_name);

    if (icon.texture.isValid()) {
      if (ImGui::ImageButton(tool->settings_button_id,
                             UI::toImTextureId(icon.texture),
                             ImVec2(buttonSize, buttonSize)) &&
          modeCoordinator_) {
        modeCoordinator_->activateBrush(brush,
                                        Core::BrushActivationReason::UserPick);
      }
    } else {
      const ImVec2 bMin = ImGui::GetCursorScreenPos();
      if (ImGui::Button(tool->settings_button_id,
                        ImVec2(buttonSize, buttonSize)) &&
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
    ImGui::SetItemTooltip("%s", tool->settings_tooltip);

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
  if (activeBrush && activeBrush->getType() == Brushes::BrushType::Creature) {
    const auto *creatureBrush =
        static_cast<const Brushes::CreatureBrush *>(activeBrush);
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
    if (brush && brush->getType() == Brushes::BrushType::Creature) {
      const auto *creatureBrush =
          static_cast<const Brushes::CreatureBrush *>(brush);
      lastCreatureBrushName_ = creatureBrush->getName();
      lastCreatureBrushIsNpc_ = creatureBrush->isNpc();
      activate(brush);
      break;
    }
  }
}

} // namespace MapEditor::UI::Panels
