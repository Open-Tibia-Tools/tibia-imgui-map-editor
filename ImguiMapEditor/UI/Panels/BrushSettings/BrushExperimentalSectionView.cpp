#include "UI/Panels/BrushSettings/BrushExperimentalSectionView.h"

#include "Brushes/BrushController.h"
#include "IconsFontAwesome6.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/BrushSettingsService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Utils/UIUtils.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <imgui.h>

namespace MapEditor::UI::Panels {

namespace {

using Services::Autoborder::BorderArtEdgeStyle;
using Services::Autoborder::BorderArtStampPattern;
using Services::Autoborder::ZOrderOverrideMode;

constexpr float kGap = 4.0f;

constexpr std::array<const char *, 2> kEdgeStyleLabels = {
    "Edge: Sharp Jagged",
    "Edge: Smooth 45-Deg",
};

constexpr std::array<const char *, 2> kStampPatternLabels = {
    "Pattern: Micro-Patch",
    "Pattern: Branching Vein",
};

constexpr std::array<const char *, 4> kFeatherScaleLabels = {
    "Wave: 1 (Fine)",
    "Wave: 2 (Medium)",
    "Wave: 3 (Wide)",
    "Wave: 4 (Broad)",
};

const char *zOrderShortLabel(ZOrderOverrideMode mode) noexcept {
  switch (mode) {
  case ZOrderOverrideMode::ForceActiveBrushOnTop:
    return "Max Z";
  case ZOrderOverrideMode::ForceActiveBrushUnderneath:
    return "Min Z";
  case ZOrderOverrideMode::StrictRmeParity:
  default:
    return "Normal";
  }
}

bool renderStyledButton(const char *label, const ImVec2 &size, bool active,
                        bool disabled, const char *tooltip) {
  ImGui::BeginDisabled(disabled);
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button,
                          ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    ImGui::PushStyleColor(ImGuiCol_Border, SemanticColors::INFO);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  }
  const bool pressed = ImGui::Button(label, size);
  if (active) {
    ImGui::PopStyleVar(1);
    ImGui::PopStyleColor(2);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  return pressed;
}

bool squareIconButton(const char *label, bool active, bool disabled,
                      const char *tooltip) {
  const float btnSize = ImGui::GetFrameHeight();
  return renderStyledButton(label, ImVec2(btnSize, btnSize), active, disabled,
                            tooltip);
}

bool renderResetButton(bool anyActive) {
  return squareIconButton(
      ICON_FA_ARROW_ROTATE_LEFT "##ExpReset", false, !anyActive,
      "Reset all experimental options to Strict RME Parity.");
}

bool renderSeedControls(Brushes::BrushController &controller, bool &autoReroll,
                        const char *prevId, const char *nextId,
                        const char *rerollId, const char *rerollTooltip,
                        bool showHint) {
  bool changed = false;
  const bool disablePrev = !controller.canStepPreviewSeedBack();
  const bool disableNext = !controller.isSeedSteppingActive();
  if (squareIconButton(prevId, false, disablePrev, "Previous Seed (Z)")) {
    if (controller.stepPreviewSeed(-1)) {
      controller.invalidatePreview();
    }
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(nextId, false, disableNext, "Next / New Seed (X)")) {
    if (controller.stepPreviewSeed(1)) {
      controller.invalidatePreview();
    }
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(rerollId, autoReroll, false, rerollTooltip)) {
    autoReroll = !autoReroll;
    changed = true;
  }
  if (showHint) {
    ImGui::SameLine(0.0f, kGap + 2.0f);
    ImGui::AlignTextToFramePadding();
    Typography::ScopedFont smallFont(Typography::Role::Small);
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
    ImGui::TextUnformatted("Z/X");
    ImGui::PopStyleColor();
  }
  return changed;
}

} // namespace

void BrushExperimentalSectionView::render(
    Services::BrushSettingsService &service,
    Brushes::BrushController &controller) const {
  const auto *activeBrush = controller.getCurrentBrush();
  if (!BrushToolOptionsModel::hasExperimentalAutoborderControls(activeBrush)) {
    return;
  }
  const bool groundOnly =
      BrushToolOptionsModel::hasExperimentalGroundOnlyControls(activeBrush);
  const bool canFeather =
      BrushToolOptionsModel::hasExperimentalFeatheringControls(activeBrush);
  const bool canBorderArt =
      BrushToolOptionsModel::hasExperimentalBorderArtControls(activeBrush);
  auto cfg = service.getExperimentalAutoborder();
  const bool anyActive = cfg.hasAnyEnabled();

  const char *headerLabel = anyActive
                                ? "Experimental (Active)###ExperimentalSection"
                                : "Experimental###ExperimentalSection";
  // Collapsed by default so Brush settings stays compact during normal mapping.
  if (!ImGui::CollapsingHeader(headerLabel)) {
    return;
  }

  ImGui::PushID("ExperimentalAutoborder");
  bool changed = false;

  if (groundOnly) {
    changed = renderZOrderRow(cfg, anyActive) || changed;
  }
  changed = renderModeSelectorRow(cfg,
                                  {.groundOnly = groundOnly,
                                   .canFeather = canFeather,
                                   .canBorderArt = canBorderArt,
                                   .anyActive = anyActive}) ||
            changed;

  if (canFeather && cfg.enable_edge_feathering) {
    changed = renderFeatheringControls(cfg, controller) || changed;
  } else if (canBorderArt && cfg.enable_border_art) {
    changed = renderBorderArtControls(cfg, controller) || changed;
  }

  ImGui::PopID();
  if (changed) {
    service.setExperimentalAutoborder(cfg);
  }
}

bool BrushExperimentalSectionView::renderZOrderRow(
    Services::Autoborder::AutoborderExperimentalConfig &cfg,
    bool anyActive) const {
  bool changed = false;
  const float frameH = ImGui::GetFrameHeight();

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Z:");
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_EQUALS "##ZNormal",
          cfg.z_order_mode == ZOrderOverrideMode::StrictRmeParity, false,
          "Normal (Strict RME Parity): use items/grounds.xml z-order.")) {
    if (cfg.z_order_mode != ZOrderOverrideMode::StrictRmeParity) {
      cfg.z_order_mode = ZOrderOverrideMode::StrictRmeParity;
      changed = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_ANGLES_UP "##ZMax",
          cfg.z_order_mode == ZOrderOverrideMode::ForceActiveBrushOnTop, false,
          "Force Active Brush On Top (Max Z): draw active brush borders "
          "above neighboring grounds.")) {
    if (cfg.z_order_mode != ZOrderOverrideMode::ForceActiveBrushOnTop) {
      cfg.z_order_mode = ZOrderOverrideMode::ForceActiveBrushOnTop;
      changed = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_ANGLES_DOWN "##ZMin",
          cfg.z_order_mode == ZOrderOverrideMode::ForceActiveBrushUnderneath,
          false,
          "Force Active Brush Underneath (Min Z): draw active brush borders "
          "below neighboring grounds.")) {
    if (cfg.z_order_mode != ZOrderOverrideMode::ForceActiveBrushUnderneath) {
      cfg.z_order_mode = ZOrderOverrideMode::ForceActiveBrushUnderneath;
      changed = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(zOrderShortLabel(cfg.z_order_mode));

  ImGui::SameLine(0.0f, kGap);
  const float avail = ImGui::GetContentRegionAvail().x;
  if (avail > frameH) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - frameH));
  }
  if (renderResetButton(anyActive)) {
    cfg.resetToStrictRmeParity();
    changed = true;
  }

  return changed;
}

bool BrushExperimentalSectionView::renderModeSelectorRow(
    Services::Autoborder::AutoborderExperimentalConfig &cfg,
    const ModeSelectorCapabilities &caps) const {
  bool changed = false;
  const float frameH = ImGui::GetFrameHeight();
  const float availW = ImGui::GetContentRegionAvail().x;
  const float segAvail =
      caps.groundOnly ? availW : std::max(0.0f, availW - frameH - kGap);
  const float segW = std::max(1.0f, (segAvail - kGap * 2.0f) / 3.0f);
  const bool offActive = !cfg.enable_edge_feathering && !cfg.enable_border_art;

  if (renderStyledButton("Off##ExpModeOff", ImVec2(segW, frameH), offActive,
                         false,
                         "Disable Smart-Auto and Raw-Shape modes.")) {
    if (!offActive) {
      cfg.setEdgeFeatheringEnabled(false);
      cfg.setBorderArtEnabled(false);
      changed = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  const char *featherTooltip =
      caps.canFeather
          ? "Smart-Auto: angular cursor-relative organic edges for Ground, "
            "Carpet, and Border brushes."
          : "Smart-Auto is available for Ground, Carpet, and Border brushes.";
  if (renderStyledButton("Smart-Auto##ExpModeFeather", ImVec2(segW, frameH),
                         cfg.enable_edge_feathering && caps.canFeather,
                         !caps.canFeather, featherTooltip)) {
    if (!cfg.enable_edge_feathering) {
      cfg.setEdgeFeatheringEnabled(true);
      changed = true;
    }
  }
  ImGui::SameLine(0.0f, kGap);
  const char *borderArtTooltip =
      caps.canBorderArt
          ? "Raw-Shape: diagonal dual-grid stamps for Ground, diagonal Carpet, "
            "and diagonal Border brushes. Fusion follows AutoBorder (A)."
          : (cfg.enable_border_art
                 ? "Raw-Shape is active for Ground and diagonal Carpet/Border "
                   "brushes only. Click Off or Reset to clear it."
                 : "Raw-Shape is available for Ground and diagonal "
                   "Carpet/Border brushes only.");
  if (renderStyledButton("Raw-Shape##ExpModeBorderArt", ImVec2(segW, frameH),
                         cfg.enable_border_art && caps.canBorderArt,
                         !caps.canBorderArt, borderArtTooltip)) {
    if (!cfg.enable_border_art) {
      cfg.setBorderArtEnabled(true);
      changed = true;
    }
  }
  if (!caps.groundOnly) {
    ImGui::SameLine(0.0f, kGap);
    if (renderResetButton(caps.anyActive)) {
      cfg.resetToStrictRmeParity();
      changed = true;
    }
  }

  return changed;
}

bool BrushExperimentalSectionView::renderFeatheringControls(
    Services::Autoborder::AutoborderExperimentalConfig &cfg,
    Brushes::BrushController &controller) const {
  bool changed = false;

  float strengthPct =
      std::clamp(cfg.edge_feathering_strength, 0.0f, 1.0f) * 100.0f;
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::SliderFloat("##FeatherStrength", &strengthPct, 0.0f, 100.0f,
                         "Strength: %.0f%%")) {
    cfg.edge_feathering_strength =
        std::clamp(strengthPct / 100.0f, 0.0f, 1.0f);
    changed = true;
  }
  Utils::SetTooltipOnHover("Smart-Auto intensity (0% to 100%).");

  cfg.edge_feathering_scale = std::clamp(cfg.edge_feathering_scale, 1, 4);
  const char *scaleLabel =
      kFeatherScaleLabels[static_cast<size_t>(cfg.edge_feathering_scale - 1)];
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::SliderInt("##FeatherScale", &cfg.edge_feathering_scale, 1, 4,
                       scaleLabel)) {
    cfg.edge_feathering_scale = std::clamp(cfg.edge_feathering_scale, 1, 4);
    changed = true;
  }
  Utils::SetTooltipOnHover(
      "Noise wave scale relative to brush size (1 = fine jagged, 4 = broad "
      "coves).");

  if (renderSeedControls(controller, cfg.edge_feathering_auto_reroll,
                         ICON_FA_CHEVRON_LEFT "##FPrev",
                         ICON_FA_CHEVRON_RIGHT "##FNext",
                         ICON_FA_SHUFFLE "##FAutoReroll",
                         "Auto-Reroll Seed After Placement", true)) {
    changed = true;
  }

  return changed;
}

bool BrushExperimentalSectionView::renderBorderArtControls(
    Services::Autoborder::AutoborderExperimentalConfig &cfg,
    Brushes::BrushController &controller) const {
  bool changed = false;

  int styleIdx = std::clamp(static_cast<int>(cfg.border_art_edge_style), 0,
                            static_cast<int>(kEdgeStyleLabels.size()) - 1);
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::Combo("##BaEdgeStyle", &styleIdx, kEdgeStyleLabels.data(),
                   static_cast<int>(kEdgeStyleLabels.size()))) {
    cfg.border_art_edge_style = static_cast<BorderArtEdgeStyle>(styleIdx);
    changed = true;
  }
  Utils::SetTooltipOnHover(
      "Edge Style: Sharp Jagged (Pure Diagonals) or Smooth 45-Deg (Marching "
      "Squares).");

  int patternIdx =
      std::clamp(static_cast<int>(cfg.border_art_stamp_pattern), 0,
                 static_cast<int>(kStampPatternLabels.size()) - 1);
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::Combo("##BaStampPattern", &patternIdx, kStampPatternLabels.data(),
                   static_cast<int>(kStampPatternLabels.size()))) {
    cfg.border_art_stamp_pattern =
        static_cast<BorderArtStampPattern>(patternIdx);
    changed = true;
  }
  Utils::SetTooltipOnHover(
      "Stamp Pattern: Micro-Patch / Chevron or Branching Vein / Cracks.");

  if (renderSeedControls(controller, cfg.border_art_auto_reroll,
                         ICON_FA_CHEVRON_LEFT "##BaPrev",
                         ICON_FA_CHEVRON_RIGHT "##BaNext",
                         ICON_FA_SHUFFLE "##BaAutoReroll",
                         "Auto-Reroll Seed After Click", false)) {
    changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_FILL_DRIP "##BaFillCore", cfg.border_art_allow_ground_core,
          false,
          "Fill Solid Core with Ground: fills solid interior tiles with "
          "ground (or exterior rim tiles when Invert Inner / Outer is enabled "
          "on outer/carpet brushes). Off keeps a hollow outline template.")) {
    cfg.border_art_allow_ground_core = !cfg.border_art_allow_ground_core;
    changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_SLASH "##BaNoStack", cfg.border_art_no_stacked_diagonals,
          false,
          "No Stacked Diagonals (1 Border/Tile): replaces stacked diagonals "
          "and saddle crossings with clean single edges.")) {
    cfg.border_art_no_stacked_diagonals = !cfg.border_art_no_stacked_diagonals;
    changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  if (squareIconButton(
          ICON_FA_CIRCLE_HALF_STROKE "##BaInvert",
          cfg.border_art_invert_inner_outer, false,
          "Invert Inner / Outer: inverts border orientation for inward rings "
          "without placing ground on outer-brush rims. Lava auto-inverts "
          "natively.")) {
    cfg.border_art_invert_inner_outer = !cfg.border_art_invert_inner_outer;
    changed = true;
  }

  return changed;
}

} // namespace MapEditor::UI::Panels
