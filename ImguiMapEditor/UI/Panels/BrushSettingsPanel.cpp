#include "BrushSettingsPanel.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

#include "IconsFontAwesome6.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Services/BrushSettingsService.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "UI/Helpers/BrushToolOptionsModel.h"

namespace MapEditor::UI::Panels {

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
    renderMainTools();
    if (BrushToolOptionsModel::hasBrushSizeControls(
            controller_ ? controller_->getCurrentBrush() : nullptr)) {
      ImGui::Separator();
      renderSize();
    }
    ImGui::Separator();
    renderOther();
    if (BrushToolOptionsModel::hasExperimentalAutoborderControls(
            controller_ ? controller_->getCurrentBrush() : nullptr)) {
      ImGui::Separator();
      renderExperimental();
    }
  }
  ImGui::End();
}

void BrushSettingsPanel::renderMainTools() {
  if (ImGui::CollapsingHeader("Main tools", ImGuiTreeNodeFlags_DefaultOpen)) {
    const auto *activeBrush = controller_->getCurrentBrush();
    const bool creatureMode = BrushToolOptionsModel::isCreatureToolMode(activeBrush);
    const float buttonSize = 34.0f;
    const float itemSpacing = ImGui::GetStyle().ItemSpacing.x;
    const float colWidth = buttonSize + itemSpacing;
    const float windowWidth = ImGui::GetContentRegionAvail().x;

    // Push tight frame padding and rounding for a sleek look
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);

    if (creatureMode) {
      // 2-column grid for place_creature and place_spawn stretching to fill the width
      if (ImGui::BeginTable("CreatureToolsGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

        // PLACE button
        ImGui::TableNextColumn();
        float cellWidth = ImGui::GetContentRegionAvail().x;
        if (cellWidth > buttonSize) {
          ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cellWidth - buttonSize) * 0.5f);
        }
        const bool isCreatureSelected = activeBrush && activeBrush->getType() == Brushes::BrushType::Creature;
        const auto creatureIcon = iconCache_->getIcon("place_creature");
        if (isCreatureSelected) {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
        } else {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
          ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.15f));
        }
        ImGui::PushID("place_creature_btn");
        if (ImGui::ImageButton("##creature", creatureIcon.textureId, ImVec2(buttonSize, buttonSize))) {
          selectCreatureTool();
        }
        ImGui::SetItemTooltip("Place Creature");
        ImGui::PopStyleColor(3);
        ImGui::PopID();

        // SPAWN button
        ImGui::TableNextColumn();
        cellWidth = ImGui::GetContentRegionAvail().x;
        if (cellWidth > buttonSize) {
          ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cellWidth - buttonSize) * 0.5f);
        }
        const bool isSpawnSelected = activeBrush && activeBrush->getType() == Brushes::BrushType::Spawn;
        const auto spawnIcon = iconCache_->getIcon("place_spawn");
        if (isSpawnSelected) {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
        } else {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
          ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
          ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.15f));
        }
        ImGui::PushID("place_spawn_btn");
        if (ImGui::ImageButton("##spawn", spawnIcon.textureId, ImVec2(buttonSize, buttonSize))) {
          controller_->activateSpawnBrush();
        }
        ImGui::SetItemTooltip("Place Spawn");
        ImGui::PopStyleColor(3);
        ImGui::PopID();

        ImGui::EndTable();
      }
    } else {
      // Dynamic column grid of 34x34 icon buttons for standard tools
      struct ToolItem {
        std::string name;
        Brushes::IBrush *brush;
        std::string tooltip;
      };

      std::vector<ToolItem> tools = {
          {"optional_border", controller_->getOptionalBorderBrush(), "Optional Border"},
          {"eraser", controller_->getEraserBrush(), "Eraser"},
          {"protection_zone", controller_->getPZBrush(), "Protection Zone"},
          {"no_pvp", controller_->getNoPvpBrush(), "No PvP Zone"},
          {"no_logout", controller_->getNoLogoutBrush(), "No Logout Zone"},
          {"pvp_zone", controller_->getPvpZoneBrush(), "PvP Zone"},
          {"door_normal", controller_->getNormalDoorBrush(), "Normal Door"},
          {"door_locked", controller_->getLockedDoorBrush(), "Locked Door"},
          {"door_magic", controller_->getMagicDoorBrush(), "Magic Door"},
          {"door_quest", controller_->getQuestDoorBrush(), "Quest Door"},
          {"door_normal_alt", controller_->getNormalAltDoorBrush(), "Normal Alt Door"},
          {"window_hatch", controller_->getHatchWindowBrush(), "Hatch Window"},
          {"window_normal", controller_->getWindowBrush(), "Window"},
          {"door_archway", controller_->getArchwayBrush(), "Archway"}};

      int totalTools = 0;
      for (const auto &tool : tools) {
        if (tool.brush) totalTools++;
      }

      int cols = static_cast<int>(std::floor(windowWidth / colWidth));
      if (cols < 1) cols = 1;
      if (cols > totalTools) cols = totalTools;

      if (ImGui::BeginTable("MainToolsGrid", cols, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoKeepColumnsVisible)) {
        for (int i = 0; i < cols; ++i) {
          ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        }

        for (const auto &tool : tools) {
          if (!tool.brush) {
            continue;
          }

          ImGui::TableNextColumn();
          
          float cellWidth = ImGui::GetContentRegionAvail().x;
          if (cellWidth > buttonSize) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (cellWidth - buttonSize) * 0.5f);
          }

          const bool isSelected = controller_->isCurrentBrush(tool.brush);
          const auto icon = iconCache_->getIcon(tool.name);

          if (isSelected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
          } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.15f));
          }

          std::string btnId = "##" + tool.name;
          ImGui::PushID(tool.name.c_str());
          if (icon.textureId != 0) {
            if (ImGui::ImageButton(btnId.c_str(), icon.textureId, ImVec2(buttonSize, buttonSize))) {
              controller_->setBrush(tool.brush);
            }
          } else {
            const ImVec2 bMin = ImGui::GetCursorScreenPos();
            if (ImGui::Button(btnId.c_str(), ImVec2(buttonSize, buttonSize))) {
              controller_->setBrush(tool.brush);
            }
            const auto ind = Utils::resolveBrushIndicator(tool.brush, nullptr, nullptr);
            if (ind != Core::TileIndicatorType::None) {
              drawTileIndicator(ImGui::GetWindowDrawList(), ind, bMin,
                                ImVec2(bMin.x + buttonSize, bMin.y + buttonSize));
            }
          }
          ImGui::SetItemTooltip("%s", tool.tooltip.c_str());

          ImGui::PopStyleColor(3);
          ImGui::PopID();
        }
        ImGui::EndTable();
      }
    }

    ImGui::PopStyleVar(2);
  }
}

void BrushSettingsPanel::selectCreatureTool() {
  if (lastCreatureBrush_) {
    controller_->setBrush(const_cast<Brushes::IBrush *>(lastCreatureBrush_));
  } else {
    // Search the registry for any CreatureBrush to use as default
    for (auto *brush : registry_->getAllBrushes()) {
      if (brush && brush->getType() == Brushes::BrushType::Creature) {
        lastCreatureBrush_ = brush;
        controller_->setBrush(brush);
        break;
      }
    }
  }
}

} // namespace MapEditor::UI::Panels
