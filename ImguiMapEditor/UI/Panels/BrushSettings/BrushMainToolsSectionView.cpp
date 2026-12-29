#include "UI/Panels/BrushSettings/BrushMainToolsSectionView.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/ICanvasModeService.h"
#include "IconsFontAwesome6.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Helpers/BuiltinToolDescriptors.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>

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

void renderIndicatorToolButton(const BrushMainToolsSectionView::Context &ctx,
                               const char *pushId, const char *buttonId,
                               const char *iconName,
                               Core::TileIndicatorType fallbackIndicator,
                               Brushes::IBrush *brush, bool isSelected,
                               float buttonSize, const char *tooltip) {
  ImGui::TableNextColumn();
  centerToolButtonInCell(buttonSize);
  const auto icon = ctx.iconCache ? ctx.iconCache->getIcon(iconName)
                                  : UI::IconTextureCache::IconInfo{};
  pushToolButtonColors(isSelected);
  ImGui::PushID(pushId);
  const ImVec2 btnMin = ImGui::GetCursorScreenPos();
  const bool clicked =
      icon.texture.isValid()
          ? ImGui::ImageButton(buttonId, UI::toImTextureId(icon.texture),
                               ImVec2(buttonSize, buttonSize))
          : ImGui::Button(buttonId, ImVec2(buttonSize, buttonSize));
  if (!icon.texture.isValid()) {
    drawTileIndicator(ImGui::GetWindowDrawList(), fallbackIndicator, btnMin,
                      ImVec2(btnMin.x + buttonSize, btnMin.y + buttonSize));
  }
  if (clicked && ctx.modeCoordinator) {
    ctx.modeCoordinator->activateBrush(brush,
                                       Core::BrushActivationReason::UserPick);
  }
  ImGui::SetItemTooltip("%s", tooltip);
  ImGui::PopStyleColor(3);
  ImGui::PopID();
}

} // namespace

void BrushMainToolsSectionView::render(const Context &ctx) {
  if (!ctx.controller) {
    return;
  }
  if (!ImGui::CollapsingHeader("Main tools", ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  const auto *activeBrush = ctx.controller->getCurrentBrush();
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
    renderCreatureToolButtons(ctx, activeBrush, kButtonSize);
  } else {
    renderStandardToolGrid(ctx, kButtonSize);
  }

  ImGui::PopStyleVar(2);
}

void BrushMainToolsSectionView::renderCreatureToolButtons(
    const Context &ctx, const Brushes::IBrush *activeBrush, float buttonSize) {
  const bool showNpcSpawn = ctx.controller && ctx.controller->mapUsesSplitSpawns();
  const int numCols = showNpcSpawn ? 3 : 2;
  if (!ImGui::BeginTable("CreatureToolsGrid", numCols,
                         ImGuiTableFlags_SizingStretchSame |
                             ImGuiTableFlags_NoKeepColumnsVisible)) {
    return;
  }
  for (int c = 0; c < numCols; ++c) {
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
  }

  ImGui::TableNextColumn();
  centerToolButtonInCell(buttonSize);
  const bool isCreatureSelected =
      activeBrush && activeBrush->getType() == Brushes::BrushType::Creature;
  const auto creatureIcon = ctx.iconCache ? ctx.iconCache->getIcon("place_creature")
                                          : UI::IconTextureCache::IconInfo{};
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
    selectCreatureTool(ctx);
  }
  ImGui::SetItemTooltip("Place Creature");
  ImGui::PopStyleColor(3);
  ImGui::PopID();

  const bool isSpawnSelected =
      ctx.controller &&
      ctx.controller->isCurrentBrush(ctx.controller->getSpawnBrush());
  renderIndicatorToolButton(ctx, "place_spawn_btn", "##spawn", "place_spawn",
                            Core::TileIndicatorType::Spawn,
                            ctx.controller->getSpawnBrush(), isSpawnSelected,
                            buttonSize,
                            showNpcSpawn ? "Place Monster Spawn" : "Place Spawn");

  if (showNpcSpawn) {
    const bool isNpcSpawnSelected =
        ctx.controller->isCurrentBrush(ctx.controller->getNpcSpawnBrush());
    renderIndicatorToolButton(
        ctx, "place_npc_spawn_btn", "##npc_spawn", "place_npc_spawn",
        Core::TileIndicatorType::NpcSpawn, ctx.controller->getNpcSpawnBrush(),
        isNpcSpawnSelected, buttonSize, "Place NPC Spawn");
  }

  ImGui::EndTable();
}

void BrushMainToolsSectionView::renderStandardToolGrid(const Context &ctx,
                                                       float buttonSize) const {
  int totalTools = 0;
  for (const BuiltinToolKind kind : kSettingsStandardToolOrder) {
    if (resolveBuiltinToolBrush(ctx.controller, kind) != nullptr) {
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
    Brushes::IBrush *brush = resolveBuiltinToolBrush(ctx.controller, kind);
    if (!tool || !tool->settings_icon_name || !tool->settings_button_id ||
        !brush) {
      continue;
    }

    ImGui::TableNextColumn();
    centerToolButtonInCell(buttonSize);

    const bool isSelected = ctx.controller->isCurrentBrush(brush);
    const auto icon = ctx.iconCache ? ctx.iconCache->getIcon(tool->settings_icon_name)
                                    : UI::IconTextureCache::IconInfo{};
    pushToolButtonColors(isSelected);
    ImGui::PushID(tool->settings_icon_name);

    if (icon.texture.isValid()) {
      if (ImGui::ImageButton(tool->settings_button_id,
                             UI::toImTextureId(icon.texture),
                             ImVec2(buttonSize, buttonSize)) &&
          ctx.modeCoordinator) {
        ctx.modeCoordinator->activateBrush(
            brush, Core::BrushActivationReason::UserPick);
      }
    } else {
      const ImVec2 bMin = ImGui::GetCursorScreenPos();
      if (ImGui::Button(tool->settings_button_id,
                        ImVec2(buttonSize, buttonSize)) &&
          ctx.modeCoordinator) {
        ctx.modeCoordinator->activateBrush(
            brush, Core::BrushActivationReason::UserPick);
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

void BrushMainToolsSectionView::selectCreatureTool(const Context &ctx) {
  if (!ctx.registry || !ctx.controller || !ctx.modeCoordinator) {
    return;
  }
  auto activate = [&ctx](Brushes::IBrush *brush) {
    ctx.modeCoordinator->activateBrush(brush,
                                       Core::BrushActivationReason::UserPick);
  };
  if (!lastCreatureBrushName_.empty()) {
    if (auto *brush = ctx.registry->getBrushForCreature(
            lastCreatureBrushName_, lastCreatureBrushIsNpc_)) {
      activate(brush);
      return;
    }
    lastCreatureBrushName_.clear();
  }
  for (auto *brush : ctx.registry->getAllBrushes()) {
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
