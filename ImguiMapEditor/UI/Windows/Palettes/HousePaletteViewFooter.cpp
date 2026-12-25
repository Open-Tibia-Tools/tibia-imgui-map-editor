#include "UI/Windows/Palettes/HousePaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {
namespace {

bool isHouseBrushActive(const Brushes::BrushController *bc) noexcept {
  return bc && bc->getCurrentBrush() &&
         bc->getCurrentBrush()->getType() == Brushes::BrushType::House;
}

bool isHouseExitBrushActive(const Brushes::BrushController *bc) noexcept {
  return bc && bc->getCurrentBrush() &&
         bc->getCurrentBrush()->getType() == Brushes::BrushType::HouseExit;
}

} // namespace

void HousePaletteView::addHouse(const HardcodedPaletteContext &ctx) {
  if (!ctx.map) {
    return;
  }
  const uint32_t newId = ctx.map->allocateHouseId();
  if (ctx.history) {
    ctx.history->beginOperation("Add house",
                                Domain::History::ActionType::Properties);
    ctx.history->recordHouseBefore(ctx.map, newId);
  }
  auto house = std::make_unique<Domain::House>(newId);
  house->name = std::format("Unnamed House #{}", newId);
  house->town_id =
      (selectedTownFilter_ > 0) ? static_cast<uint32_t>(selectedTownFilter_) : 0u;
  ctx.map->addHouse(std::move(house));
  if (ctx.history) {
    ctx.history->endOperation(ctx.map);
  }
  selectHouse(ctx, newId, true, false);
  if (ctx.onMapModified) {
    ctx.onMapModified();
  }
}

void HousePaletteView::requestDeleteHouse(const HardcodedPaletteContext &ctx,
                                          uint32_t houseId) {
  if (!ctx.map) {
    return;
  }
  const auto *house = ctx.map->getHouse(houseId);
  if (!house) {
    return;
  }
  pendingDeleteHouseId_ = houseId;
  const std::string displayName =
      house->name.empty() ? std::format("House {}", house->id) : house->name;
  const size_t tileCount = house->tiles.size();
  const std::string msg =
      std::format("Delete house '{}' (#{})?\nThis will clear {} tile(s) and its exit.",
                  displayName, house->id, tileCount);
  deleteConfirm_.show("Delete House", msg, ICON_FA_TRASH " Delete", true);
}

float HousePaletteView::footerHeight(
    const HardcodedPaletteContext & /*ctx*/) const noexcept {
  const float h = (ImGui::GetCurrentContext() != nullptr)
                      ? ImGui::GetFrameHeight()
                      : 22.0f;
  const float sp = (ImGui::GetCurrentContext() != nullptr)
                       ? ImGui::GetStyle().ItemSpacing.y
                       : 4.0f;
  return h * 2.0f + sp * 2.0f + 2.0f;
}

void HousePaletteView::renderFooter(const HardcodedPaletteContext &ctx) {
  const bool hasMap = (ctx.map != nullptr);
  const bool hasHouse = hasMap && selectedHouseId_ != 0 &&
                        ctx.map->getHouse(selectedHouseId_) != nullptr;
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float fullW = ImGui::GetContentRegionAvail().x;
  const float row1BtnW = std::max(40.0f, (fullW - gap * 2.0f) / 3.0f);
  const float row2BtnW = std::max(40.0f, (fullW - gap) / 2.0f);

  ImGui::Separator();

  ImGui::BeginDisabled(!hasMap);
  if (ImGui::Button(ICON_FA_CIRCLE_PLUS " Add", ImVec2(row1BtnW, 0))) {
    addHouse(ctx);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Add a new house");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasHouse);
  if (ImGui::Button(ICON_FA_PEN " Edit", ImVec2(row1BtnW, 0))) {
    editDialog_.open(*ctx.map, selectedHouseId_);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Edit selected house properties");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasHouse);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(row1BtnW, 0))) {
    requestDeleteHouse(ctx, selectedHouseId_);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Delete selected house and clear its tiles");
  }

  auto renderToggle = [&](const char *label, bool active, const char *tip,
                          bool exitMode) {
    int pushed = 0;
    if (active) {
      const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
      ImGui::PushStyleColor(ImGuiCol_Button, accent);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            SemanticColors::Lighten(accent, 0.08f));
      ImGui::PushStyleColor(ImGuiCol_Text,
                            SemanticColors::AccentButtonText(accent));
      pushed = 3;
    }
    ImGui::BeginDisabled(!hasHouse || !ctx.brushController ||
                         !ctx.modeCoordinator);
    if (ImGui::Button(label, ImVec2(row2BtnW, 0))) {
      selectHouse(ctx, selectedHouseId_, true, exitMode);
    }
    ImGui::EndDisabled();
    if (pushed > 0) {
      ImGui::PopStyleColor(pushed);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", tip);
    }
  };

  renderToggle(ICON_FA_PAINTBRUSH " House tiles",
               isHouseBrushActive(ctx.brushController),
               "Paint tiles belonging to the selected house", false);
  ImGui::SameLine();
  renderToggle(ICON_FA_DOOR_OPEN " Select exit",
               isHouseExitBrushActive(ctx.brushController),
               "Place the exit door position for the selected house", true);
}

void HousePaletteView::renderModals(const HardcodedPaletteContext &ctx) {
  const auto editRes = editDialog_.render(ctx.map, ctx.history);
  if (editRes.saved) {
    selectedHouseId_ = editRes.houseId;
    if (ctx.brushController) {
      if (auto *hb = ctx.brushController->getHouseBrush()) {
        hb->setHouseId(selectedHouseId_);
      }
      if (auto *heb = ctx.brushController->getHouseExitBrush()) {
        heb->setHouseId(selectedHouseId_);
      }
    }
    if (ctx.onActiveHouseChanged) {
      ctx.onActiveHouseChanged(selectedHouseId_);
    }
    if (ctx.onMapModified) {
      ctx.onMapModified();
    }
  }

  if (deleteConfirm_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && pendingDeleteHouseId_ != 0) {
    const uint32_t delId = pendingDeleteHouseId_;
    pendingDeleteHouseId_ = 0;
    if (ctx.history) {
      ctx.history->beginOperation("Delete house",
                                  Domain::History::ActionType::Delete);
      ctx.history->recordHouseBefore(ctx.map, delId);
      for (const auto &pos : ctx.map->collectHouseTilePositions(delId)) {
        ctx.history->recordTileBefore(pos, ctx.map->getTile(pos));
      }
    }
    ctx.map->cleanAndRemoveHouse(delId);
    if (ctx.history) {
      ctx.history->endOperation(ctx.map);
    }
    if (ctx.brushController) {
      bool resetBrush = false;
      bool wasSelected = false;
      const auto *selected = ctx.brushController->getSelectedBrush();
      if (auto *hb = ctx.brushController->getHouseBrush();
          hb && hb->getHouseId() == delId) {
        hb->setHouseId(0);
        resetBrush = true;
        wasSelected = wasSelected || (selected == hb);
      }
      if (auto *heb = ctx.brushController->getHouseExitBrush();
          heb && heb->getHouseId() == delId) {
        heb->setHouseId(0);
        resetBrush = true;
        wasSelected = wasSelected || (selected == heb);
      }
      if (wasSelected && ctx.modeCoordinator) {
        ctx.modeCoordinator->forgetSelectedBrush();
      } else if (resetBrush) {
        ctx.brushController->invalidatePreview();
      }
    }
    if (selectedHouseId_ == delId) {
      selectedHouseId_ = 0;
      if (ctx.onActiveHouseChanged) {
        ctx.onActiveHouseChanged(0);
      }
    }
    if (ctx.onMapModified) {
      ctx.onMapModified();
    }
  }
}

} // namespace MapEditor::UI
