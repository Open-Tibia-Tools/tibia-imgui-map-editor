#include "UI/Windows/PaletteWindow.h"

#include "Domain/Palette/Palette.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

constexpr const char *kDisabledTilesetTooltip =
    "Tileset selector is disabled while 'Filter all' search is active";

} // namespace

std::string PaletteWindow::currentWindowTitle() const {
  const char *icon = ICON_FA_PALETTE;
  std::string label =
      activeDynamicName_.empty() ? "Palette" : activeDynamicName_;
  if (!activeHardcodedId_.empty()) {
    if (const auto *hp = findHardcoded(activeHardcodedId_)) {
      icon = hp->icon();
      label = std::string(hp->displayName());
    }
  }
  if (instanceId_ > 1) {
    return std::format("{} {} ({})###PaletteWindow_{}", icon, label,
                       instanceId_, instanceId_);
  }
  return std::format("{} {}###PaletteWindow_1", icon, label);
}

void PaletteWindow::renderPaletteSwitcher() {
  std::string currentLabel =
      activeDynamicName_.empty() ? "Palette" : activeDynamicName_;
  if (!activeHardcodedId_.empty()) {
    if (const auto *hp = findHardcoded(activeHardcodedId_)) {
      currentLabel = std::format("{} {}", hp->icon(), hp->displayName());
    }
  } else if (!activeDynamicName_.empty()) {
    currentLabel = std::format("{} {}", ICON_FA_PALETTE, activeDynamicName_);
  }

  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##PaletteSwitcher", currentLabel.c_str())) {
    if (paletteRegistry_) {
      int idx = 0;
      for (const auto &name : paletteRegistry_->getPaletteNames()) {
        ImGui::PushID(idx++);
        const bool isSel =
            activeHardcodedId_.empty() && activeDynamicName_ == name;
        const std::string itemLbl = std::format("{} {}", ICON_FA_PALETTE, name);
        if (ImGui::Selectable(itemLbl.c_str(), isSel)) {
          selectDynamicPalette(name);
        }
        if (isSel) {
          ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
      }
    }

    ImGui::Separator();
    for (const auto &hp : hardcodedPalettes_) {
      if (!hp->isAvailable(hardcodedCtx_)) {
        continue;
      }
      ImGui::PushID(hp->id().data(), hp->id().data() + hp->id().size());
      const bool isSel = (activeHardcodedId_ == hp->id());
      const std::string itemLbl =
          std::format("{} {}", hp->icon(), hp->displayName());
      if (ImGui::Selectable(itemLbl.c_str(), isSel)) {
        selectHardcodedPalette(hp->id());
      }
      if (isSel) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
}

void PaletteWindow::renderDynamicBody(bool useHorizontalLayout,
                                      float controlsPanelWidth) {
  if (palette_ && palette_->getTilesetCount() != tilesetNames_.size()) {
    refreshDynamicTilesetList();
  }
  const bool globalFilterActive = gridWidget_.isGlobalFilterActive();
  if (tilesetNames_.empty() && !globalFilterActive) {
    renderPaletteSwitcher();
    ImGui::Spacing();
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tilesets in this palette");
    return;
  }

  syncActiveBrushSelection();
  const bool disableLocalSelector = gridWidget_.isGlobalFilterActive();

  if (useHorizontalLayout) {
    if (ImGui::BeginChild("ControlsPanel", ImVec2(controlsPanelWidth, -1),
                          ImGuiChildFlags_Borders)) {
      renderPaletteSwitcher();
      ImGui::Spacing();
      gridWidget_.renderControlsOnly(true);
      ImGui::Separator();
      const float listH = ImGui::GetContentRegionAvail().y;
      if (ImGui::BeginChild("TilesetList", ImVec2(-1, listH),
                            ImGuiChildFlags_None)) {
        bool hoveredDisabled = false;
        ImGui::BeginDisabled(disableLocalSelector);
        for (size_t i = 0; i < tilesetNames_.size(); ++i) {
          ImGui::PushID(static_cast<int>(i));
          const bool isSel = (selectedTilesetIndex_ == static_cast<int>(i));
          const auto label = getTilesetDisplayLabel(i);
          if (isSel) {
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
          }
          if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) {
            selectTileset(i);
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
      gridWidget_.renderGridOnly();
    }
    ImGui::EndChild();
    return;
  }

  renderPaletteSwitcher();
  ImGui::Spacing();
  if (selectedTilesetIndex_ >= static_cast<int>(tilesetNames_.size())) {
    selectedTilesetIndex_ =
        tilesetNames_.empty() ? 0 : static_cast<int>(tilesetNames_.size()) - 1;
  }
  const auto previewLabel =
      tilesetNames_.empty()
          ? std::string{}
          : getTilesetDisplayLabel(static_cast<size_t>(selectedTilesetIndex_));
  ImGui::SetNextItemWidth(-1);
  ImGui::BeginDisabled(disableLocalSelector);
  if (!tilesetNames_.empty() &&
      ImGui::BeginCombo("##TilesetCombo", previewLabel.c_str())) {
    for (size_t i = 0; i < tilesetNames_.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const bool isSel = (selectedTilesetIndex_ == static_cast<int>(i));
      const auto label = getTilesetDisplayLabel(i);
      if (ImGui::Selectable(label.c_str(), isSel)) {
        selectTileset(i);
      }
      if (isSel) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (disableLocalSelector && !tilesetNames_.empty()) {
    Utils::SetTooltipOnHover(kDisabledTilesetTooltip,
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
  ImGui::Spacing();
  gridWidget_.renderControlsOnly(false);
  ImGui::Separator();
  ImGui::Spacing();
  gridWidget_.renderGridOnly();
}

void PaletteWindow::renderHardcodedBody(IHardcodedPalette &hp,
                                        bool useHorizontalLayout,
                                        float controlsPanelWidth) {
  const float footerH = hp.footerHeight(hardcodedCtx_);
  const float bodyReserveH =
      (footerH > 0.0f) ? (footerH + ImGui::GetStyle().ItemSpacing.y) : 0.0f;

  if (useHorizontalLayout) {
    if (ImGui::BeginChild("ControlsPanel", ImVec2(controlsPanelWidth, -1),
                          ImGuiChildFlags_Borders)) {
      renderPaletteSwitcher();
      ImGui::Spacing();
      hp.renderControls(hardcodedCtx_, true);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("GridPanel", ImVec2(0, -1), ImGuiChildFlags_None)) {
      if (ImGui::BeginChild("##HardcodedBodyArea", ImVec2(0, -bodyReserveH),
                            ImGuiChildFlags_None)) {
        hp.renderBody(hardcodedCtx_, true);
      }
      ImGui::EndChild();
      if (footerH > 0.0f) {
        hp.renderFooter(hardcodedCtx_);
      }
    }
    ImGui::EndChild();
    return;
  }
  renderPaletteSwitcher();
  ImGui::Spacing();
  hp.renderControls(hardcodedCtx_, false);
  ImGui::Separator();
  ImGui::Spacing();
  if (ImGui::BeginChild("##HardcodedBodyArea", ImVec2(0, -bodyReserveH),
                        ImGuiChildFlags_None)) {
    hp.renderBody(hardcodedCtx_, false);
  }
  ImGui::EndChild();
  if (footerH > 0.0f) {
    hp.renderFooter(hardcodedCtx_);
  }
}

void PaletteWindow::notifyMapSessionChanged() {
  for (auto &hp : hardcodedPalettes_) {
    if (hp) {
      hp->onMapSessionChanged();
    }
  }
}

void PaletteWindow::saveInactiveHardcodedStates(
    Domain::MapBrushSessionState &out) const {
  for (const auto &hp : hardcodedPalettes_) {
    if (hp && hp->id() != activeHardcodedId_) {
      hp->saveMapSessionState(out);
    }
  }
}

void PaletteWindow::saveActiveHardcodedState(
    Domain::MapBrushSessionState &out) const {
  if (activeHardcodedId_.empty()) {
    return;
  }
  if (const auto *hp = findHardcoded(activeHardcodedId_)) {
    hp->saveMapSessionState(out);
  }
}

void PaletteWindow::saveMapSessionState(
    Domain::MapBrushSessionState &out) const {
  saveInactiveHardcodedStates(out);
  saveActiveHardcodedState(out);
}

void PaletteWindow::restoreMapSessionState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  for (auto &hp : hardcodedPalettes_) {
    if (hp) {
      hp->restoreMapSessionState(state, map);
    }
  }
}

void PaletteWindow::renderHardcodedModals() {
  ImGui::PushID(static_cast<int>(instanceId_));
  for (auto &hp : hardcodedPalettes_) {
    if (!hp) {
      continue;
    }
    ImGui::PushID(hp->id().data(), hp->id().data() + hp->id().size());
    hp->renderModals(hardcodedCtx_);
    ImGui::PopID();
  }
  ImGui::PopID();
}

bool PaletteWindow::render() {
  if (!initialized_) {
    return true;
  }
  if (!visible_) {
    renderHardcodedModals();
    return true;
  }

  ImGui::SetNextWindowSize(ImVec2(350, 450), ImGuiCond_FirstUseEver);
  if (focusRequested_) {
    ImGui::SetNextWindowFocus();
    focusRequested_ = false;
  }

  bool windowOpen = true;
  const std::string title = currentWindowTitle();
  if (ImGui::Begin(title.c_str(), &windowOpen)) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
      wasFocusedThisFrame_ = true;
    }
    ensureValidSelection();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool horizontal = avail.x > avail.y * 1.3f;
    const float ctrlW = std::clamp(avail.x * 0.32f, 160.0f, 210.0f);
    if (!activeHardcodedId_.empty()) {
      if (auto *hp = findHardcoded(activeHardcodedId_)) {
        renderHardcodedBody(*hp, horizontal, ctrlW);
      }
    } else {
      renderDynamicBody(horizontal, ctrlW);
    }
  }
  ImGui::End();

  renderHardcodedModals();

  if (!windowOpen) {
    visible_ = false;
  }
  return true;
}

} // namespace MapEditor::UI
