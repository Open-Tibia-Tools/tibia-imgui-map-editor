#include "UI/Windows/PaletteWindowRenderer.h"

#include "Domain/Palette/Palette.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/TilesetGridWidget.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <unordered_map>

namespace MapEditor::UI {
namespace {

constexpr const char *kDisabledTilesetTooltip =
    "Tileset selector is disabled while 'Filter all' search is active";

} // namespace

void PaletteWindowRenderer::rebuildTilesetLabels(
    std::span<const std::string> tilesetNames,
    const Domain::Palette::Palette *palette) {
  tilesetDisplayLabels_.clear();
  tilesetDisplayLabels_.reserve(tilesetNames.size());

  std::unordered_map<std::string_view, size_t> nameCounts;
  nameCounts.reserve(tilesetNames.size());
  for (const auto &name : tilesetNames) {
    ++nameCounts[name];
  }

  for (size_t i = 0; i < tilesetNames.size(); ++i) {
    const auto &name = tilesetNames[i];
    const std::string safeName = Utils::escapeImGuiLabel(name);
    if (nameCounts[name] <= 1) {
      tilesetDisplayLabels_.push_back(std::format("{}##tileset_{}", safeName, i));
      continue;
    }
    const auto *ts = palette ? palette->getTilesetAt(i) : nullptr;
    const auto stem =
        (ts && !ts->getSourceFile().empty())
            ? Utils::escapeImGuiLabel(
                  MapEditor::Utils::fromUtf8Path(ts->getSourceFile().stem()))
            : std::format("{}", i);
    tilesetDisplayLabels_.push_back(
        std::format("{} [{}]##tileset_{}", safeName, stem, i));
  }
}

void PaletteWindowRenderer::clearTilesetLabels() noexcept {
  tilesetDisplayLabels_.clear();
}

const std::string &
PaletteWindowRenderer::tilesetDisplayLabel(size_t index) const {
  static const std::string kEmpty;
  if (index >= tilesetDisplayLabels_.size()) {
    return kEmpty;
  }
  return tilesetDisplayLabels_[index];
}

std::string PaletteWindowRenderer::formatWindowTitle(
    uint32_t instanceId, std::string_view activeDynamicName,
    std::string_view activeHardcodedId,
    const IHardcodedPalette *activeHardcoded) const {
  const char *icon = ICON_FA_PALETTE;
  std::string label =
      activeDynamicName.empty() ? "Palette" : std::string(activeDynamicName);
  if (!activeHardcodedId.empty() && activeHardcoded != nullptr) {
    icon = activeHardcoded->icon();
    label = std::string(activeHardcoded->displayName());
  }
  const std::string safeLabel = Utils::escapeImGuiLabel(label);
  if (instanceId > 1) {
    return std::format("{} {} ({})###PaletteWindow_{}", icon, safeLabel,
                       instanceId, instanceId);
  }
  return std::format("{} {}###PaletteWindow_1", icon, safeLabel);
}

void PaletteWindowRenderer::renderPaletteSwitcher(
    const PaletteWindowRenderView &view,
    PaletteWindowRenderAction &action) const {
  std::string currentLabel = view.activeDynamicName.empty()
                                 ? "Palette"
                                 : std::string(view.activeDynamicName);
  if (!view.activeHardcodedId.empty() && view.activeHardcoded != nullptr) {
    currentLabel = std::format("{} {}", view.activeHardcoded->icon(),
                               view.activeHardcoded->displayName());
  } else if (!view.activeDynamicName.empty()) {
    currentLabel =
        std::format("{} {}", ICON_FA_PALETTE, view.activeDynamicName);
  }

  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##PaletteSwitcher", currentLabel.c_str())) {
    if (view.paletteRegistry) {
      int idx = 0;
      for (const auto &name : view.paletteRegistry->getPaletteNames()) {
        ImGui::PushID(idx++);
        const bool isSel =
            view.activeHardcodedId.empty() && view.activeDynamicName == name;
        const std::string itemLbl =
            std::format("{} {}", ICON_FA_PALETTE, Utils::escapeImGuiLabel(name));
        if (ImGui::Selectable(itemLbl.c_str(), isSel)) {
          action.selectDynamicPalette = name;
        }
        if (isSel) {
          ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
      }
    }

    ImGui::Separator();
    for (const auto &hp : view.hardcodedPalettes) {
      if (!hp || !view.hardcodedCtx || !hp->isAvailable(*view.hardcodedCtx)) {
        continue;
      }
      ImGui::PushID(hp->id().data(), hp->id().data() + hp->id().size());
      const bool isSel = (view.activeHardcodedId == hp->id());
      const std::string itemLbl =
          std::format("{} {}", hp->icon(), hp->displayName());
      if (ImGui::Selectable(itemLbl.c_str(), isSel)) {
        action.selectHardcodedId = std::string(hp->id());
      }
      if (isSel) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
}

void PaletteWindowRenderer::renderDynamicHorizontal(
    const PaletteWindowRenderView &view, float controlsPanelWidth,
    bool disableLocalSelector, PaletteWindowRenderAction &action) const {
  if (ImGui::BeginChild("ControlsPanel", ImVec2(controlsPanelWidth, -1),
                        ImGuiChildFlags_Borders)) {
    renderPaletteSwitcher(view, action);
    ImGui::Spacing();
    view.gridWidget->renderControlsOnly(true);
    ImGui::Separator();
    const float listH = ImGui::GetContentRegionAvail().y;
    if (ImGui::BeginChild("TilesetList", ImVec2(-1, listH),
                          ImGuiChildFlags_None)) {
      bool hoveredDisabled = false;
      ImGui::BeginDisabled(disableLocalSelector);
      for (size_t i = 0; i < view.tilesetNames.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool isSel = (view.selectedTilesetIndex == static_cast<int>(i));
        const std::string &label = tilesetDisplayLabel(i);
        if (isSel) {
          ImGui::PushStyleColor(ImGuiCol_Button,
                                ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        }
        if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) {
          action.selectTilesetIndex = i;
        }
        if (isSel) {
          ImGui::PopStyleColor();
        }
        if (disableLocalSelector &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          hoveredDisabled = true;
        }
        ImGui::PopID();
      }
      ImGui::EndDisabled();
      if (hoveredDisabled) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(kDisabledTilesetTooltip);
        ImGui::EndTooltip();
      }
    }
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::SameLine();
  if (ImGui::BeginChild("GridPanel", ImVec2(0, -1), ImGuiChildFlags_None)) {
    view.gridWidget->renderGridOnly();
  }
  ImGui::EndChild();
}

void PaletteWindowRenderer::renderDynamicVertical(
    const PaletteWindowRenderView &view, bool disableLocalSelector,
    PaletteWindowRenderAction &action) const {
  renderPaletteSwitcher(view, action);
  ImGui::Spacing();
  const int safeIndex =
      view.tilesetNames.empty()
          ? 0
          : std::clamp(view.selectedTilesetIndex, 0,
                       static_cast<int>(view.tilesetNames.size()) - 1);
  const std::string &previewLabel =
      tilesetDisplayLabel(static_cast<size_t>(safeIndex));
  ImGui::SetNextItemWidth(-1);
  ImGui::BeginDisabled(disableLocalSelector);
  if (!view.tilesetNames.empty() &&
      ImGui::BeginCombo("##TilesetCombo", previewLabel.c_str())) {
    for (size_t i = 0; i < view.tilesetNames.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const bool isSel = (safeIndex == static_cast<int>(i));
      const std::string &label = tilesetDisplayLabel(i);
      if (ImGui::Selectable(label.c_str(), isSel)) {
        action.selectTilesetIndex = i;
      }
      if (isSel) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (disableLocalSelector && !view.tilesetNames.empty()) {
    Utils::SetTooltipOnHover(kDisabledTilesetTooltip,
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
  ImGui::Spacing();
  view.gridWidget->renderControlsOnly(false);
  ImGui::Separator();
  ImGui::Spacing();
  view.gridWidget->renderGridOnly();
}

void PaletteWindowRenderer::renderDynamicBody(
    const PaletteWindowRenderView &view, bool useHorizontalLayout,
    float controlsPanelWidth, PaletteWindowRenderAction &action) const {
  if (!view.gridWidget) {
    return;
  }
  const bool globalFilterActive = view.gridWidget->isGlobalFilterActive();
  if (view.tilesetNames.empty() && !globalFilterActive) {
    renderPaletteSwitcher(view, action);
    ImGui::Spacing();
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tilesets in this palette");
    return;
  }

  if (useHorizontalLayout) {
    renderDynamicHorizontal(view, controlsPanelWidth, globalFilterActive,
                            action);
  } else {
    renderDynamicVertical(view, globalFilterActive, action);
  }
}

void PaletteWindowRenderer::renderHardcodedBody(
    const PaletteWindowRenderView &view, IHardcodedPalette &hp,
    bool useHorizontalLayout, float controlsPanelWidth,
    PaletteWindowRenderAction &action) const {
  if (!view.hardcodedCtx) {
    return;
  }
  const HardcodedPaletteContext &ctx = *view.hardcodedCtx;
  const float footerH = hp.footerHeight(ctx);
  const float bodyReserveH =
      (footerH > 0.0f) ? (footerH + ImGui::GetStyle().ItemSpacing.y) : 0.0f;

  if (useHorizontalLayout) {
    if (ImGui::BeginChild("ControlsPanel", ImVec2(controlsPanelWidth, -1),
                          ImGuiChildFlags_Borders)) {
      renderPaletteSwitcher(view, action);
      ImGui::Spacing();
      hp.renderControls(ctx, true);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("GridPanel", ImVec2(0, -1), ImGuiChildFlags_None)) {
      if (ImGui::BeginChild("##HardcodedBodyArea", ImVec2(0, -bodyReserveH),
                            ImGuiChildFlags_None)) {
        hp.renderBody(ctx, true);
      }
      ImGui::EndChild();
      if (footerH > 0.0f) {
        hp.renderFooter(ctx);
      }
    }
    ImGui::EndChild();
    return;
  }

  renderPaletteSwitcher(view, action);
  ImGui::Spacing();
  hp.renderControls(ctx, false);
  ImGui::Separator();
  ImGui::Spacing();
  if (ImGui::BeginChild("##HardcodedBodyArea", ImVec2(0, -bodyReserveH),
                        ImGuiChildFlags_None)) {
    hp.renderBody(ctx, false);
  }
  ImGui::EndChild();
  if (footerH > 0.0f) {
    hp.renderFooter(ctx);
  }
}

PaletteWindowRenderAction
PaletteWindowRenderer::renderBody(const PaletteWindowRenderView &view) const {
  PaletteWindowRenderAction action{};
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const bool horizontal = avail.x > avail.y * 1.3f;
  const float ctrlW = std::clamp(avail.x * 0.32f, 160.0f, 210.0f);

  if (!view.activeHardcodedId.empty()) {
    if (view.activeHardcoded != nullptr) {
      renderHardcodedBody(view, *view.activeHardcoded, horizontal, ctrlW,
                          action);
    }
  } else {
    renderDynamicBody(view, horizontal, ctrlW, action);
  }
  return action;
}

void PaletteWindowRenderer::renderHardcodedModals(
    uint32_t instanceId,
    std::span<const std::unique_ptr<IHardcodedPalette>> hardcodedPalettes,
    const HardcodedPaletteContext &ctx) const {
  ImGui::PushID(static_cast<int>(instanceId));
  for (const auto &hp : hardcodedPalettes) {
    if (!hp) {
      continue;
    }
    ImGui::PushID(hp->id().data(), hp->id().data() + hp->id().size());
    hp->renderModals(ctx);
    ImGui::PopID();
  }
  ImGui::PopID();
}

} // namespace MapEditor::UI
