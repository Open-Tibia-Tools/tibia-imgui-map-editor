#include "BrushSettingsPanel.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Core/Config.h"
#include "IconsFontAwesome6.h"
#include "Services/BrushSettingsService.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Panels {

namespace {

bool renderActiveSquareIconButton(const char *label, bool active, bool disabled,
                                  const std::string &tooltip) {
  const float frameH = ImGui::GetFrameHeight();
  if (active && !disabled) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 0.2f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
  }
  ImGui::BeginDisabled(disabled);
  const bool clicked = ImGui::Button(label, ImVec2(frameH, frameH));
  ImGui::EndDisabled();
  if (active && !disabled) {
    ImGui::PopStyleColor(3);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", tooltip.c_str());
  }
  return clicked;
}

void renderPopupClusterButtons(const char *resetLabel, const char *closeLabel,
                               const std::function<void()> &onReset) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frameH = ImGui::GetFrameHeight();
  const float btnW = std::max(ImGui::CalcTextSize(resetLabel).x,
                              ImGui::CalcTextSize(closeLabel).x) +
                     style.FramePadding.x * 2.0f;
  const float clusterW = btnW * 2.0f + style.ItemSpacing.x;
  const float availW = ImGui::GetContentRegionAvail().x;
  if (availW > clusterW) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availW - clusterW));
  }
  if (ImGui::Button(resetLabel, ImVec2(btnW, frameH))) {
    onReset();
  }
  ImGui::SameLine();
  if (ImGui::Button(closeLabel, ImVec2(btnW, frameH))) {
    ImGui::CloseCurrentPopup();
  }
}

} // namespace

void BrushSettingsPanel::renderOther() {
  const auto *activeBrush = controller_->getCurrentBrush();
  const bool showThickness = BrushToolOptionsModel::hasThicknessControl(activeBrush);
  const bool showRandomizeDoodads =
      BrushToolOptionsModel::hasRandomizeDoodadsControl(activeBrush);
  const bool showRawLikeSimone =
      BrushToolOptionsModel::hasRawLikeSimoneControl(activeBrush);
  const bool showSpawn = BrushToolOptionsModel::hasSpawnControls(activeBrush);
  const bool showPreviewBorder = BrushToolOptionsModel::hasPreviewBorderControl(activeBrush);
  const bool showAutoBorder = BrushToolOptionsModel::hasAutoBorderControl(activeBrush);
  const bool showLockDoors = BrushToolOptionsModel::hasLockDoorsControl(activeBrush);
  const bool showDrawBelow =
      BrushToolOptionsModel::hasDrawOnFloorBelowControl(activeBrush);
  const bool showStructureProtection =
      BrushToolOptionsModel::hasStructureProtectionControls(activeBrush);

  if (!showThickness && !showRandomizeDoodads && !showRawLikeSimone &&
      !showSpawn && !showPreviewBorder && !showAutoBorder && !showLockDoors &&
      !showDrawBelow && !showStructureProtection) {
    return;
  }

  if (!ImGui::CollapsingHeader("Other", ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  const float alignX = 120.0f;
  const float frameH = ImGui::GetFrameHeight();
  const bool hasNumericInputs = showThickness || showSpawn;

  // --- Part 1: Numeric Inputs (Aligned) ---
  if (showThickness) {
    const auto *doodadBrush =
        dynamic_cast<const Brushes::DoodadBrush *>(activeBrush);
    const bool thicknessEffective =
        !activeBrush->oneSizeFitsAll() && service_->getBrushOffsets().size() > 1;
    const bool customThickness = service_->getUseCustomThickness();
    int thicknessPercent = std::clamp(
        static_cast<int>(std::round(controller_->getBrushThickness() * 100.0f)),
        0, 100);
    ImGui::PushID("thickness_reset");
    const std::string tip =
        !thicknessEffective
            ? "Thickness applies only to multi-tile scatter doodads (size > 1x1, non-one_size)."
            : (customThickness
                   ? "Using custom thickness (click to use XML default)"
                   : "Using XML default thickness (click to override)");
    if (renderActiveSquareIconButton(ICON_FA_PAINTBRUSH, customThickness,
                                     !thicknessEffective, tip)) {
      const bool nextCustom = !customThickness;
      if (nextCustom && doodadBrush) {
        service_->setCustomThicknessMod(
            std::clamp(doodadBrush->getThickness(), 0.0f, 1.0f));
      }
      service_->setUseCustomThickness(nextCustom);
    }
    ImGui::PopID();

    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("T");
    ImGui::SameLine();
    ImGui::BeginDisabled(!thicknessEffective);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##Thickness", &thicknessPercent, 0, 100, "%d%%")) {
      controller_->setBrushThickness(static_cast<float>(thicknessPercent) / 100.0f);
    }
    ImGui::EndDisabled();
    if (!thicknessEffective &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(
          "Thickness applies only to multi-tile scatter doodads (size > 1x1, non-one_size).");
    }
  }

  if (showSpawn) {
    int spawnTime = service_->getDefaultSpawnTime();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Spawntime");
    ImGui::SameLine();
    ImGui::SetCursorPosX(alignX);
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::InputInt("##Spawntime", &spawnTime, 10, 60)) {
      service_->setDefaultSpawnTime(std::clamp(
          spawnTime, Config::Spawn::MIN_SPAWN_TIME, Config::Spawn::MAX_SPAWN_TIME));
    }

    if (const auto *creatureBrush =
            dynamic_cast<const Brushes::CreatureBrush *>(activeBrush);
        creatureBrush && !creatureBrush->isNpc() &&
        controller_->mapUsesSplitSpawns()) {
      int weight = service_->getDefaultCreatureWeight();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Weight");
      ImGui::SameLine();
      ImGui::SetCursorPosX(alignX);
      ImGui::SetNextItemWidth(120.0f);
      if (ImGui::InputInt("##CreatureWeight", &weight, 10, 50)) {
        service_->setDefaultCreatureWeight(std::clamp(
            weight, Config::Spawn::MIN_CREATURE_WEIGHT,
            Config::Spawn::MAX_CREATURE_WEIGHT));
      }
    }

    int spawnSize = service_->getDefaultSpawnRadius();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Spawn Size");
    ImGui::SameLine();
    ImGui::SetCursorPosX(alignX);
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::InputInt("##SpawnSize", &spawnSize, 1, 1)) {
      spawnSize = std::clamp(
          spawnSize, Services::BrushSettingsService::MIN_SPAWN_RADIUS,
          Services::BrushSettingsService::MAX_SPAWN_RADIUS);
      service_->setDefaultSpawnRadius(spawnSize);
    }
  }

  // --- Part 2: Separator ---
  const bool hasCheckboxes = showRandomizeDoodads || showRawLikeSimone ||
                             showSpawn || showPreviewBorder ||
                             showAutoBorder || showLockDoors ||
                             showDrawBelow || showStructureProtection;
  if (hasNumericInputs && hasCheckboxes) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
  }

  // --- Part 3: Checkboxes & Compact Controls ---
  if (showRandomizeDoodads) {
    bool randomizeDoodads = service_->getRandomizeDoodads();
    if (ImGui::Checkbox("Randomize Doodads", &randomizeDoodads)) {
      service_->setRandomizeDoodads(randomizeDoodads);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "After each stamp, pick a weighted random variant (excluding chance=0) "
          "and fresh scatter seed. Press Z to step back to the exact previous stamp.");
    }
    bool eraseLike = service_->getDoodadBrushEraseLike();
    if (ImGui::Checkbox("Erase matching doodad only", &eraseLike)) {
      service_->setDoodadBrushEraseLike(eraseLike);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "When Ctrl-erasing, remove only items belonging to the active doodad brush "
          "instead of any doodad item (non-doodad ground/wall items are always protected).");
    }
  }

  if (showRawLikeSimone) {
    bool rawLikeSimone = service_->getRawLikeSimone();
    if (ImGui::Checkbox("RAW like Simone", &rawLikeSimone)) {
      service_->setRawLikeSimone(rawLikeSimone);
    }
  }

  if (showSpawn) {
    bool autoSpawn = service_->getAutoCreateSpawn();
    if (ImGui::Checkbox("Place spawn with creature", &autoSpawn)) {
      service_->setAutoCreateSpawn(autoSpawn);
    }
  }

  auto renderStructureProtectionButtons = [&](bool sameLine, float spacing) {
    if (!showStructureProtection) return;
    if (sameLine) {
      ImGui::SameLine(0.0f, spacing);
    }
    const bool protectWalls = service_->getProtectWalls();
    const bool protectMountains = service_->getProtectMountains();
    const std::string wallTip = std::format(
        "Protect Walls & Buildings ({})\nStops ground/carpet brushes and "
        "borders at walls, windows, and doors so they do not leak into rooms.",
        protectWalls ? "ON" : "OFF");
    if (renderActiveSquareIconButton(ICON_FA_BUILDING_SHIELD "##protect_walls",
                                     protectWalls, false, wallTip)) {
      service_->setProtectWalls(!protectWalls);
    }
    ImGui::SameLine(0.0f, 3.0f);
    const std::string mtnTip = std::format(
        "Protect Mountains & Cliffs ({})\nPreserves 2.5D blocking "
        "mountain/earth grounds and cliff borders unless painting with a "
        "mountain/earth brush.",
        protectMountains ? "ON" : "OFF");
    if (renderActiveSquareIconButton(
            ICON_FA_HILL_ROCKSLIDE "##protect_mountains", protectMountains,
            false, mtnTip)) {
      service_->setProtectMountains(!protectMountains);
    }
  };

  if (showAutoBorder) {
    bool autoBorder = service_->getAutoBorder();
    if (ImGui::Checkbox("Automated Bordering (A)", &autoBorder)) {
      service_->setAutoBorder(autoBorder);
    }
    const bool showOptionalBorder =
        BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(activeBrush);
    if (showOptionalBorder) {
      bool alwaysOptional = service_->getAlwaysApplyOptionalBorder();
      ImGui::SameLine();
      const std::string optTip = std::format(
          "Always apply optional border ({})\nApplies optional borders "
          "around brushes with <optional> rules (e.g. mountains).",
          (autoBorder && alwaysOptional) ? "ON" : "OFF");
      if (renderActiveSquareIconButton(ICON_FA_BORDER_ALL "##auto_opt_border",
                                       alwaysOptional, !autoBorder, optTip)) {
        service_->setAlwaysApplyOptionalBorder(!alwaysOptional);
      }
    }
    renderStructureProtectionButtons(
        true, showOptionalBorder ? 3.0f : ImGui::GetStyle().ItemSpacing.x);
  } else if (showStructureProtection) {
    renderStructureProtectionButtons(false, 0.0f);
  }

  if (showDrawBelow) {
    bool drawBelow = service_->isDrawOnFloorBelow();
    if (ImGui::Checkbox("Draw on floor below", &drawBelow)) {
      service_->setDrawOnFloorBelow(drawBelow);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!drawBelow);
    if (ImGui::Button(ICON_FA_GEAR "##floor_below_cfg",
                      ImVec2(frameH, frameH))) {
      ImGui::OpenPopup("FloorBelowOffsetPopup");
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Configure floor-below X/Y offset");
    }
    if (ImGui::BeginPopup("FloorBelowOffsetPopup")) {
      ImGui::TextUnformatted("Floor Below Offset");
      ImGui::Separator();
      int ox = service_->getFloorBelowOffsetX();
      int oy = service_->getFloorBelowOffsetY();
      ImGui::SetNextItemWidth(96.0f);
      if (ImGui::InputInt("X Offset (-1 to 1)", &ox, 1, 1)) {
        service_->setFloorBelowOffsetX(std::clamp(ox, -1, 1));
      }
      ImGui::SetNextItemWidth(96.0f);
      if (ImGui::InputInt("Y Offset (-1 to 1)", &oy, 1, 1)) {
        service_->setFloorBelowOffsetY(std::clamp(oy, -1, 1));
      }
      ImGui::Spacing();
      renderPopupClusterButtons("Reset (-1, -1)", "Close", [this]() {
        service_->setFloorBelowOffsetX(-1);
        service_->setFloorBelowOffsetY(-1);
      });
      ImGui::EndPopup();
    }
  }

  if (showPreviewBorder) {
    bool previewBorder = service_->getPreviewBorder();
    if (ImGui::Checkbox("Preview Border", &previewBorder)) {
      service_->setPreviewBorder(previewBorder);
    }
  }

  if (showLockDoors) {
    bool lockDoors = service_->getLockDoors();
    if (ImGui::Checkbox("Lock Doors", &lockDoors)) {
      service_->setLockDoors(lockDoors);
    }
    bool autoDoorId = service_->getAutoAssignDoorId();
    if (ImGui::Checkbox("Auto-assign House Door ID", &autoDoorId)) {
      service_->setAutoAssignDoorId(autoDoorId);
    }
  }
}

} // namespace MapEditor::UI::Panels
