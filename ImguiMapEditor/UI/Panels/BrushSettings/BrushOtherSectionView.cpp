#include "UI/Panels/BrushSettings/BrushOtherSectionView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Core/Config.h"
#include "IconsFontAwesome6.h"
#include "Services/BrushSettingsService.h"
#include "UI/Core/Theme.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <imgui.h>

namespace MapEditor::UI::Panels {

namespace {

template <typename TooltipFn>
bool renderActiveSquareIconButton(const char *label, bool active, bool disabled,
                                  TooltipFn &&renderTooltip) {
  const float frameH = ImGui::GetFrameHeight();
  const bool highlight = active && !disabled;
  if (highlight) {
    const ImVec4 activeBg = SemanticColors::Darken(SemanticColors::SAVED, 0.12f);
    ImGui::PushStyleColor(ImGuiCol_Button, activeBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          SemanticColors::Lighten(activeBg, 0.10f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          SemanticColors::Darken(activeBg, 0.10f));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          SemanticColors::AccentButtonText(activeBg));
  }
  ImGui::BeginDisabled(disabled);
  const bool clicked = ImGui::Button(label, ImVec2(frameH, frameH));
  ImGui::EndDisabled();
  if (highlight) {
    ImGui::PopStyleColor(4);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    renderTooltip();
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

void renderThicknessControl(Services::BrushSettingsService &service,
                            Brushes::BrushController &controller,
                            const Brushes::IBrush *activeBrush) {
  const auto *doodadBrush =
      Brushes::asBrush<Brushes::DoodadBrush>(activeBrush);
  const bool thicknessEffective =
      !activeBrush->oneSizeFitsAll() &&
      (service.getEffectiveWidth() > 1 || service.getEffectiveHeight() > 1);
  const bool customThickness = service.getUseCustomThickness();
  int thicknessPercent = std::clamp(
      static_cast<int>(std::round(controller.getBrushThickness() * 100.0f)), 0,
      100);

  ImGui::PushID("thickness_reset");
  const bool toggled = renderActiveSquareIconButton(
      ICON_FA_PAINTBRUSH, customThickness, !thicknessEffective, [&]() {
        const char *tip =
            !thicknessEffective
                ? "Thickness applies only to multi-tile scatter doodads "
                  "(size > 1x1, non-one_size)."
                : (customThickness
                       ? "Using custom thickness (click to use XML default)"
                       : "Using XML default thickness (click to override)");
        ImGui::SetTooltip("%s", tip);
      });
  if (toggled) {
    const bool nextCustom = !customThickness;
    if (nextCustom && doodadBrush) {
      service.setCustomThicknessMod(
          std::clamp(doodadBrush->getThickness(), 0.0f, 1.0f));
    }
    service.setUseCustomThickness(nextCustom);
  }
  ImGui::PopID();

  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("T");
  ImGui::SameLine();
  ImGui::BeginDisabled(!thicknessEffective);
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::SliderInt("##Thickness", &thicknessPercent, 0, 100, "%d%%")) {
    controller.setBrushThickness(static_cast<float>(thicknessPercent) / 100.0f);
  }
  ImGui::EndDisabled();
  if (!thicknessEffective &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(
        "Thickness applies only to multi-tile scatter doodads "
        "(size > 1x1, non-one_size).");
  }
}

void renderSpawnControls(Services::BrushSettingsService &service,
                         Brushes::BrushController &controller,
                         const Brushes::IBrush *activeBrush) {
  constexpr float kAlignX = 120.0f;

  int spawnTime = service.getDefaultSpawnTime();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Spawntime");
  ImGui::SameLine();
  ImGui::SetCursorPosX(kAlignX);
  ImGui::SetNextItemWidth(120.0f);
  if (ImGui::InputInt("##Spawntime", &spawnTime, 10, 60)) {
    service.setDefaultSpawnTime(std::clamp(
        spawnTime, Config::Spawn::MIN_SPAWN_TIME, Config::Spawn::MAX_SPAWN_TIME));
  }

  if (const auto *creatureBrush =
          Brushes::asBrush<Brushes::CreatureBrush>(activeBrush);
      creatureBrush && !creatureBrush->isNpc() &&
      controller.mapUsesSplitSpawns()) {
    int weight = service.getDefaultCreatureWeight();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Weight");
    ImGui::SameLine();
    ImGui::SetCursorPosX(kAlignX);
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::InputInt("##CreatureWeight", &weight, 10, 50)) {
      service.setDefaultCreatureWeight(std::clamp(
          weight, Config::Spawn::MIN_CREATURE_WEIGHT,
          Config::Spawn::MAX_CREATURE_WEIGHT));
    }
  }

  int spawnSize = service.getDefaultSpawnRadius();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Spawn Size");
  ImGui::SameLine();
  ImGui::SetCursorPosX(kAlignX);
  ImGui::SetNextItemWidth(120.0f);
  if (ImGui::InputInt("##SpawnSize", &spawnSize, 1, 1)) {
    spawnSize = std::clamp(
        spawnSize, Services::BrushSettingsService::MIN_SPAWN_RADIUS,
        Services::BrushSettingsService::MAX_SPAWN_RADIUS);
    service.setDefaultSpawnRadius(spawnSize);
  }
}

void renderStructureProtectionButtons(Services::BrushSettingsService &service,
                                      bool sameLine, float spacing) {
  if (sameLine) {
    ImGui::SameLine(0.0f, spacing);
  }
  const bool protectWalls = service.getProtectWalls();
  const bool protectMountains = service.getProtectMountains();
  if (renderActiveSquareIconButton(
          ICON_FA_BUILDING_SHIELD "##protect_walls", protectWalls, false,
          [protectWalls]() {
            ImGui::SetTooltip(
                "Protect Walls & Buildings (%s)\nStops ground/carpet/border "
                "brushes and auto-borders at walls, windows, and doors so they "
                "do not leak into rooms.",
                protectWalls ? "ON" : "OFF");
          })) {
    service.setProtectWalls(!protectWalls);
  }
  ImGui::SameLine(0.0f, 3.0f);
  if (renderActiveSquareIconButton(
          ICON_FA_HILL_ROCKSLIDE "##protect_mountains", protectMountains, false,
          [protectMountains]() {
            ImGui::SetTooltip(
                "Protect Mountains & Cliffs (%s)\nPreserves 2.5D blocking "
                "mountain/earth grounds and cliff borders unless painting with "
                "a mountain/earth brush.",
                protectMountains ? "ON" : "OFF");
          })) {
    service.setProtectMountains(!protectMountains);
  }
}

void renderAutoBorderControls(Services::BrushSettingsService &service,
                              const Brushes::IBrush *activeBrush,
                              bool showAutoBorder,
                              bool showStructureProtection) {
  if (!showAutoBorder) {
    if (showStructureProtection) {
      renderStructureProtectionButtons(service, false, 0.0f);
    }
    return;
  }

  bool autoBorder = service.getAutoBorder();
  if (ImGui::Checkbox("Automated Bordering (A)", &autoBorder)) {
    service.setAutoBorder(autoBorder);
  }
  const bool showOptionalBorder =
      BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(activeBrush);
  if (showOptionalBorder) {
    const bool alwaysOptional = service.getAlwaysApplyOptionalBorder();
    ImGui::SameLine();
    if (renderActiveSquareIconButton(
            ICON_FA_BORDER_ALL "##auto_opt_border", alwaysOptional, !autoBorder,
            [autoBorder, alwaysOptional]() {
              ImGui::SetTooltip(
                  "Always apply optional border (%s)\nApplies optional borders "
                  "around brushes with <optional> rules (e.g. mountains).",
                  (autoBorder && alwaysOptional) ? "ON" : "OFF");
            })) {
      service.setAlwaysApplyOptionalBorder(!alwaysOptional);
    }
  }
  if (showStructureProtection) {
    renderStructureProtectionButtons(
        service, true,
        showOptionalBorder ? 3.0f : ImGui::GetStyle().ItemSpacing.x);
  }
}

void renderFloorBelowControls(Services::BrushSettingsService &service) {
  const float frameH = ImGui::GetFrameHeight();
  bool drawBelow = service.isDrawOnFloorBelow();
  if (ImGui::Checkbox("Draw on floor below", &drawBelow)) {
    service.setDrawOnFloorBelow(drawBelow);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!drawBelow);
  if (ImGui::Button(ICON_FA_GEAR "##floor_below_cfg", ImVec2(frameH, frameH))) {
    ImGui::OpenPopup("FloorBelowOffsetPopup");
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Configure floor-below X/Y offset");
  }
  if (ImGui::BeginPopup("FloorBelowOffsetPopup")) {
    ImGui::TextUnformatted("Floor Below Offset");
    ImGui::Separator();
    int ox = service.getFloorBelowOffsetX();
    int oy = service.getFloorBelowOffsetY();
    ImGui::SetNextItemWidth(96.0f);
    if (ImGui::InputInt("X Offset (-1 to 1)", &ox, 1, 1)) {
      service.setFloorBelowOffsetX(std::clamp(ox, -1, 1));
    }
    ImGui::SetNextItemWidth(96.0f);
    if (ImGui::InputInt("Y Offset (-1 to 1)", &oy, 1, 1)) {
      service.setFloorBelowOffsetY(std::clamp(oy, -1, 1));
    }
    ImGui::Spacing();
    renderPopupClusterButtons("Reset (-1, -1)", "Close", [&service]() {
      service.setFloorBelowOffsetX(-1);
      service.setFloorBelowOffsetY(-1);
    });
    ImGui::EndPopup();
  }
}

} // namespace

bool BrushOtherSectionView::Visibility::any() const noexcept {
  return hasNumericInputs() || hasCheckboxes();
}

bool BrushOtherSectionView::Visibility::hasNumericInputs() const noexcept {
  return thickness || spawn;
}

bool BrushOtherSectionView::Visibility::hasCheckboxes() const noexcept {
  return randomizeDoodads || rawLikeSimone || spawn || previewBorder ||
         autoBorder || lockDoors || drawBelow || structureProtection ||
         borderInvert || borderGroundMerge;
}

BrushOtherSectionView::Visibility
BrushOtherSectionView::resolveVisibility(const Brushes::IBrush *activeBrush) {
  return Visibility{
      .thickness = BrushToolOptionsModel::hasThicknessControl(activeBrush),
      .randomizeDoodads =
          BrushToolOptionsModel::hasRandomizeDoodadsControl(activeBrush),
      .rawLikeSimone =
          BrushToolOptionsModel::hasRawLikeSimoneControl(activeBrush),
      .spawn = BrushToolOptionsModel::hasSpawnControls(activeBrush),
      .previewBorder =
          BrushToolOptionsModel::hasPreviewBorderControl(activeBrush),
      .autoBorder = BrushToolOptionsModel::hasAutoBorderControl(activeBrush),
      .lockDoors = BrushToolOptionsModel::hasLockDoorsControl(activeBrush),
      .drawBelow =
          BrushToolOptionsModel::hasDrawOnFloorBelowControl(activeBrush),
      .structureProtection =
          BrushToolOptionsModel::hasStructureProtectionControls(activeBrush),
      .borderInvert =
          BrushToolOptionsModel::hasBorderInvertControl(activeBrush),
      .borderGroundMerge =
          BrushToolOptionsModel::hasBorderGroundMergeControl(activeBrush),
  };
}

void BrushOtherSectionView::render(Services::BrushSettingsService &service,
                                   Brushes::BrushController &controller) const {
  const auto *activeBrush = controller.getCurrentBrush();
  const Visibility vis = resolveVisibility(activeBrush);
  if (!vis.any()) {
    return;
  }

  if (!ImGui::CollapsingHeader("Other", ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  if (vis.thickness) {
    renderThicknessControl(service, controller, activeBrush);
  }
  if (vis.spawn) {
    renderSpawnControls(service, controller, activeBrush);
  }

  if (vis.hasNumericInputs() && vis.hasCheckboxes()) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
  }

  renderTopCheckboxes(service, vis);
  renderBorderOptions(service, activeBrush, vis);
  if (vis.drawBelow) {
    renderFloorBelowControls(service);
  }
  renderBottomCheckboxes(service, vis);
}

void BrushOtherSectionView::renderTopCheckboxes(
    Services::BrushSettingsService &service, const Visibility &vis) const {
  if (vis.randomizeDoodads) {
    bool randomizeDoodads = service.getRandomizeDoodads();
    if (ImGui::Checkbox("Randomize Doodads", &randomizeDoodads)) {
      service.setRandomizeDoodads(randomizeDoodads);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "After each stamp, pick a weighted random variant (excluding "
          "chance=0) and fresh scatter seed. Press Z to step back to the exact "
          "previous stamp.");
    }
  }
  if (vis.rawLikeSimone) {
    bool rawLikeSimone = service.getRawLikeSimone();
    if (ImGui::Checkbox("RAW like Simone", &rawLikeSimone)) {
      service.setRawLikeSimone(rawLikeSimone);
    }
  }
  if (vis.spawn) {
    bool autoSpawn = service.getAutoCreateSpawn();
    if (ImGui::Checkbox("Place spawn with creature", &autoSpawn)) {
      service.setAutoCreateSpawn(autoSpawn);
    }
  }
}

void BrushOtherSectionView::renderBorderOptions(
    Services::BrushSettingsService &service, const Brushes::IBrush *activeBrush,
    const Visibility &vis) const {
  renderAutoBorderControls(service, activeBrush, vis.autoBorder,
                           vis.structureProtection);
  if (vis.borderInvert) {
    bool invertEdges = service.getBorderBrushInvertEdges();
    if (ImGui::Checkbox("Invert border edges", &invertEdges)) {
      service.setBorderBrushInvertEdges(invertEdges);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Flips border edge orientation 180 degrees (N<->S, E<->W, "
          "inner<->outer corners).\nUseful for shoreline / water / acid border "
          "templates.");
    }
  }
  if (vis.borderGroundMerge) {
    const bool autoBorder = service.getAutoBorder();
    bool mergeWithGround = service.getBorderBrushMergeWithGround();
    ImGui::BeginDisabled(!autoBorder);
    if (ImGui::Checkbox("Merge manual borders", &mergeWithGround)) {
      service.setBorderBrushMergeWithGround(mergeWithGround);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(
          "Requires Automated Bordering.\n"
          "ON: Ground auto-border merges matching manual border edges on "
          "neighbor tiles (e.g. N + E -> DNE), preserves unrelated manual "
          "borders, and clears matching manual borders on painted ground.\n"
          "OFF: Ground auto-border replaces manual borders on affected "
          "tiles.");
    }
  }
}

void BrushOtherSectionView::renderBottomCheckboxes(
    Services::BrushSettingsService &service, const Visibility &vis) const {
  if (vis.previewBorder) {
    bool previewBorder = service.getPreviewBorder();
    if (ImGui::Checkbox("Preview Border", &previewBorder)) {
      service.setPreviewBorder(previewBorder);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "When Automated Bordering is ON:\n"
          "ON: Simulates live auto-bordering and neighbor border updates before "
          "clicking.\n"
          "OFF: Previews only direct brush placement on cursor tiles without "
          "border simulation (clicking still applies Automated Bordering).");
    }
  }

  if (vis.lockDoors) {
    bool lockDoors = service.getLockDoors();
    if (ImGui::Checkbox("Lock Doors", &lockDoors)) {
      service.setLockDoors(lockDoors);
    }
    bool autoDoorId = service.getAutoAssignDoorId();
    if (ImGui::Checkbox("Auto-assign House Door ID", &autoDoorId)) {
      service.setAutoAssignDoorId(autoDoorId);
    }
  }
}

} // namespace MapEditor::UI::Panels
