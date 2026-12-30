#include "UI/Windows/Palettes/HousePaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/MapBrushSessionState.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {
namespace {

bool hasValidPos(const Domain::Position &pos) noexcept {
  return pos.x > 0 && pos.y > 0;
}

bool isHouseBrushActive(const Brushes::BrushController *bc) noexcept {
  return bc && bc->getCurrentBrush() &&
         bc->getCurrentBrush()->getType() == Brushes::BrushType::House;
}

bool isHouseExitBrushActive(const Brushes::BrushController *bc) noexcept {
  return bc && bc->getCurrentBrush() &&
         bc->getCurrentBrush()->getType() == Brushes::BrushType::HouseExit;
}

std::string formatWithCommas(uint32_t value) {
  const std::string raw = std::to_string(value);
  std::string out;
  out.reserve(raw.size() + raw.size() / 3);
  const size_t len = raw.size();
  for (size_t i = 0; i < len; ++i) {
    if (i > 0 && ((len - i) % 3) == 0) {
      out.push_back(',');
    }
    out.push_back(raw[i]);
  }
  return out;
}

} // namespace

const char *HousePaletteView::icon() const noexcept { return ICON_FA_HOUSE; }

void HousePaletteView::onActivated(const HardcodedPaletteContext &ctx) {
  pendingActiveHouseReset_ = false;
  if (selectedHouseId_ != 0 && ctx.map &&
      ctx.map->getHouse(selectedHouseId_) != nullptr) {
    selectHouse(ctx, selectedHouseId_, true, houseExitMode_);
    return;
  }
  if (ctx.onActiveHouseChanged) {
    ctx.onActiveHouseChanged(0);
  }
  if (ctx.brushController && ctx.brushController->hasBrush() &&
      ctx.modeCoordinator) {
    ctx.modeCoordinator->setBaseTool(Core::CanvasBaseTool::Select);
  }
}

void HousePaletteView::onMapSessionChanged() {
  filterBuffer_[0] = '\0';
  selectedTownFilter_ = -1;
  selectedHouseId_ = 0;
  houseExitMode_ = false;
  pendingActiveHouseReset_ = true;
  editDialog_.reset();
  feedbackOwner_.cancelPending();
  cachedMap_ = nullptr;
  cachedRevision_ = 0;
  cachedSqm_.clear();
  cachedFallbackSqm_.clear();
}

void HousePaletteView::saveMapSessionState(
    Domain::MapBrushSessionState &out) const {
  if (selectedHouseId_ != 0) {
    out.house_id = selectedHouseId_;
    out.house_exit_mode = houseExitMode_;
  }
}

void HousePaletteView::restoreMapSessionState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  if (map && state.house_id != 0 && map->getHouse(state.house_id) != nullptr) {
    selectedHouseId_ = state.house_id;
    houseExitMode_ = state.house_exit_mode;
    pendingActiveHouseReset_ = false;
  } else {
    selectedHouseId_ = 0;
    houseExitMode_ = false;
  }
}

void HousePaletteView::onSessionUnbound() { onMapSessionChanged(); }

size_t HousePaletteView::getCachedSqm(const Domain::ChunkedMap &map,
                                      const Domain::House &house) const {
  if (cachedMap_ != &map || cachedRevision_ != map.getRevision()) {
    cachedMap_ = &map;
    cachedRevision_ = map.getRevision();
    cachedSqm_.clear();
    cachedFallbackSqm_.clear();
    bool anyEmpty = false;
    for (const auto &[id, ptr] : map.getHouses()) {
      if (ptr && ptr->tiles.empty()) {
        anyEmpty = true;
        break;
      }
    }
    if (anyEmpty) {
      cachedFallbackSqm_ = Domain::computeFallbackHouseWalkableSizes(map);
    }
  }
  auto it = cachedSqm_.find(house.id);
  if (it != cachedSqm_.end()) {
    return it->second;
  }
  const size_t sqm = Domain::computeHouseWalkableSize(
      map, house, cachedFallbackSqm_.empty() ? nullptr : &cachedFallbackSqm_);
  cachedSqm_.emplace(house.id, sqm);
  return sqm;
}

void HousePaletteView::selectHouse(const HardcodedPaletteContext &ctx,
                                   uint32_t houseId, bool activateBrush,
                                   bool exitMode) {
  selectedHouseId_ = houseId;
  pendingActiveHouseReset_ = false;
  if (activateBrush) {
    houseExitMode_ = exitMode;
  }
  if (ctx.brushController) {
    if (auto *hb = ctx.brushController->getHouseBrush()) {
      hb->setHouseId(houseId);
    }
    if (auto *heb = ctx.brushController->getHouseExitBrush()) {
      heb->setHouseId(houseId);
    }
    if (activateBrush && houseId != 0 && ctx.modeCoordinator) {
      Brushes::IBrush *target =
          exitMode ? static_cast<Brushes::IBrush *>(
                         ctx.brushController->getHouseExitBrush())
                   : static_cast<Brushes::IBrush *>(
                         ctx.brushController->getHouseBrush());
      ctx.modeCoordinator->activateBrush(
          target, Core::BrushActivationReason::UserPick);
    }
  }
  if (ctx.onActiveHouseChanged) {
    ctx.onActiveHouseChanged(houseId);
  }
}

void HousePaletteView::renderControls(const HardcodedPaletteContext &ctx,
                                      bool /*horizontal*/) {
  if (pendingActiveHouseReset_) {
    pendingActiveHouseReset_ = false;
    if (ctx.onActiveHouseChanged) {
      ctx.onActiveHouseChanged(0);
    }
  }
  ImGui::SetNextItemWidth(-1);
  if (ctx.map) {
    std::string townLabel = "All Towns";
    if (selectedTownFilter_ == 0) {
      townLabel = "No Town";
    } else if (selectedTownFilter_ > 0) {
      if (const auto *town =
              ctx.map->getTown(static_cast<uint32_t>(selectedTownFilter_))) {
        townLabel =
            town->name.empty() ? std::format("Town {}", town->id) : town->name;
      } else {
        selectedTownFilter_ = -1;
      }
    }
    if (ImGui::BeginCombo("##HouseTownFilter", townLabel.c_str())) {
      if (ImGui::Selectable("All Towns", selectedTownFilter_ == -1)) {
        selectedTownFilter_ = -1;
      }
      std::vector<const Domain::ChunkedMap::Town *> sortedTowns;
      for (const auto &town : ctx.map->getTowns()) {
        sortedTowns.push_back(&town);
      }
      std::sort(sortedTowns.begin(), sortedTowns.end(),
                [](const auto *a, const auto *b) { return a->id < b->id; });
      for (const auto *town : sortedTowns) {
        ImGui::PushID(static_cast<int>(town->id));
        const std::string lbl =
            town->name.empty() ? std::format("Town {}", town->id)
                               : Utils::escapeImGuiLabel(town->name);
        if (ImGui::Selectable(lbl.c_str(),
                              selectedTownFilter_ == static_cast<int32_t>(town->id))) {
          selectedTownFilter_ = static_cast<int32_t>(town->id);
        }
        ImGui::PopID();
      }
      ImGui::Separator();
      if (ImGui::Selectable("No Town", selectedTownFilter_ == 0)) {
        selectedTownFilter_ = 0;
      }
      ImGui::EndCombo();
    }
  }

  renderEntityListToolbar("##house_tb", sortMode_, filterBuffer_.data(),
                          filterBuffer_.size());
}

void HousePaletteView::renderHouseTooltip(
    const Domain::ChunkedMap &map, const Domain::House &house,
    size_t walkableSqm, const std::string &formattedRent) const {
  ImGui::BeginTooltip();
  const std::string tipTitle = std::format(
      "{} {} (#{})", house.is_guildhall ? "[GH]" : "[House]",
      house.name.empty() ? "Unnamed House" : house.name, house.id);
  ImGui::TextUnformatted(tipTitle.c_str());

  std::string townName = "No Town";
  if (house.town_id > 0) {
    if (const auto *town = map.getTown(house.town_id)) {
      townName =
          town->name.empty() ? std::format("Town {}", town->id) : town->name;
    } else {
      townName = std::format("Town {} (missing)", house.town_id);
    }
  }
  const std::string townLine = std::format("Town: {}", townName);
  ImGui::TextUnformatted(townLine.c_str());

  const std::string sizeLine =
      (house.tiles.size() != walkableSqm)
          ? std::format("Size: {} sqm ({} tiles)", walkableSqm,
                        house.tiles.size())
          : std::format("Size: {} sqm", walkableSqm);
  ImGui::TextUnformatted(sizeLine.c_str());

  const std::string rentLine = std::format("Rent: {} gp", formattedRent);
  ImGui::TextUnformatted(rentLine.c_str());
  if (house.beds >= 0) {
    const std::string bedsLine = std::format("Beds: {}", house.beds);
    ImGui::TextUnformatted(bedsLine.c_str());
  }
  if (hasValidPos(house.entry_position)) {
    const std::string exitLine =
        std::format("Exit: ({}, {}, {})", house.entry_position.x,
                    house.entry_position.y, house.entry_position.z);
    ImGui::TextUnformatted(exitLine.c_str());
  } else {
    ImGui::TextDisabled("Exit: Not set");
  }
  ImGui::Separator();
  ImGui::TextDisabled(
      "Double-click to go to house | Right-click for actions");
  ImGui::EndTooltip();
}

void HousePaletteView::renderHouseCard(
    const HardcodedPaletteContext &ctx, const Domain::House &house,
    int rowIndex, ImDrawList *dl, float availW, float cardH,
    const PaletteSlotColors &colors, uint32_t idCol, uint32_t rentCol) {
  ImGui::PushID(static_cast<int>(house.id));
  const ImVec2 cMin = ImGui::GetCursorScreenPos();
  const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
  ImGui::InvisibleButton("##house_card", ImVec2(availW, cardH));
  const bool hovered = ImGui::IsItemHovered();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    const bool keepExit =
        ctx.brushController && ctx.brushController->getCurrentBrush() &&
        ctx.brushController->getCurrentBrush()->getType() ==
            Brushes::BrushType::HouseExit;
    selectHouse(ctx, house.id, true, keepExit);
  }
  if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      ctx.onNavigateToPosition) {
    if (hasValidPos(house.entry_position)) {
      ctx.onNavigateToPosition(house.entry_position);
    } else if (!house.tiles.empty()) {
      ctx.onNavigateToPosition(house.tiles.front());
    }
  }
  if (ImGui::BeginPopupContextItem("##house_ctx")) {
    if (ImGui::MenuItem("Go to Exit", nullptr, false,
                        hasValidPos(house.entry_position) &&
                            ctx.onNavigateToPosition != nullptr)) {
      ctx.onNavigateToPosition(house.entry_position);
    }
    if (ImGui::MenuItem("Go to House Tile", nullptr, false,
                        !house.tiles.empty() &&
                            ctx.onNavigateToPosition != nullptr)) {
      ctx.onNavigateToPosition(house.tiles.front());
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Edit House...")) {
      selectHouse(ctx, house.id, false);
      editDialog_.open(*ctx.map, house.id);
    }
    if (ImGui::MenuItem("Set House Exit")) {
      selectHouse(ctx, house.id, true, true);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Delete House...")) {
      selectHouse(ctx, house.id, false);
      requestDeleteHouse(ctx, house.id);
    }
    ImGui::EndPopup();
  }

  const std::string idxText = std::format("#{}", rowIndex + 1);
  const std::string subId = std::format("ID: {}", house.id);
  const std::string formattedRent = formatWithCommas(house.rent);
  const std::string subRent = std::format("Rent: {} gp", formattedRent);
  const size_t walkableSqm = getCachedSqm(*ctx.map, house);
  const std::string rightMeta = std::format("({} sqm)", walkableSqm);

  if (hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    renderHouseTooltip(*ctx.map, house, walkableSqm, formattedRent);
  }

  drawPaletteEntityCard(
      dl,
      PaletteEntityCardSpec{
          .minPos = cMin,
          .maxPos = cMax,
          .indexText = idxText,
          .indicator = house.is_guildhall ? Core::TileIndicatorType::GuildHall
                                          : Core::TileIndicatorType::House,
          .title = house.name,
          .subtitle = subId,
          .subtitleColor = idCol,
          .subtitleSecond = subRent,
          .subtitleSecondColor = rentCol,
          .rightBadge = rightMeta,
          .selected = (selectedHouseId_ == house.id),
          .hovered = hovered,
      },
      colors);
  ImGui::PopID();
}

void HousePaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                  bool /*horizontal*/) {
  if (!ctx.map) {
    ImGui::TextDisabled(ICON_FA_HOUSE " Load a map to view houses");
    return;
  }

  const std::string_view needle = MapEditor::Utils::trimAsciiWhitespace(filterBuffer_.data());
  std::vector<const Domain::House *> filtered;
  const auto &houses = ctx.map->getHouses();
  filtered.reserve(houses.size());
  for (const auto &[id, housePtr] : houses) {
    if (!housePtr) {
      continue;
    }
    if (selectedTownFilter_ == 0 && housePtr->town_id != 0) {
      continue;
    }
    if (selectedTownFilter_ > 0 &&
        housePtr->town_id != static_cast<uint32_t>(selectedTownFilter_)) {
      continue;
    }
    if (!needle.empty()) {
      const std::string idStr = std::to_string(housePtr->id);
      if (!MapEditor::Utils::containsInsensitive(housePtr->name, needle) &&
          idStr.find(needle) == std::string::npos) {
        continue;
      }
    }
    filtered.push_back(housePtr.get());
  }

  std::sort(filtered.begin(), filtered.end(),
            [this](const Domain::House *a, const Domain::House *b) {
              if (sortMode_ == EntitySortMode::DefaultAsc) {
                return a->id < b->id;
              }
              const int cmp =
                  MapEditor::Utils::compareIgnoreCaseAscii(a->name, b->name);
              if (cmp != 0) {
                return (sortMode_ == EntitySortMode::AlphaAsc) ? (cmp < 0)
                                                               : (cmp > 0);
              }
              return a->id < b->id;
            });

  const PaletteSlotColors colors = resolvePaletteSlotColors();
  const ImU32 idCol = ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText());
  const ImU32 rentCol =
      ImGui::ColorConvertFloat4ToU32(SemanticColors::WarningText());
  const float cardH = paletteEntityCardHeight();

  if (ImGui::BeginChild("##HouseList", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
    if (filtered.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_HOUSE " No houses found");
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float availW = std::max(32.0f, ImGui::GetContentRegionAvail().x);
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(filtered.size()), cardH + 2.0f);
      while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          renderHouseCard(ctx, *filtered[static_cast<size_t>(i)], i, dl, availW,
                          cardH, colors, idCol, rentCol);
        }
      }
    }
  }
  ImGui::EndChild();
}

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
  if (!ctx.map || !ctx.feedbackSink) {
    return;
  }
  const auto *house = ctx.map->getHouse(houseId);
  if (!house) {
    return;
  }
  feedbackOwner_.cancelPending();
  const std::string displayName =
      house->name.empty() ? std::format("House {}", house->id) : house->name;
  const size_t tileCount = house->tiles.size();
  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedbackSink,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = Core::UserFeedback::Severity::Warning,
          .title = "Delete House",
          .message = std::format(
              "Delete house '{}' (#{})?\nThis will clear {} tile(s) and its exit.",
              displayName, house->id, tileCount),
          .source = "HousePalette",
          .owner_token = feedbackOwner_.token(),
          .confirm_label = "Delete",
          .confirm_icon = ICON_FA_TRASH,
          .confirm_emphasis =
              Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, ctx, houseId]() { executeDeleteHouse(ctx, houseId); },
          .cancel_icon = ICON_FA_XMARK,
      });
}

void HousePaletteView::executeDeleteHouse(const HardcodedPaletteContext &ctx,
                                          uint32_t delId) {
  if (!ctx.map || delId == 0 || ctx.map->getHouse(delId) == nullptr) {
    return;
  }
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
  Utils::SetTooltipOnHover(
      hasMap ? "Add a new house" : "Load a map to add a house",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasHouse);
  if (ImGui::Button(ICON_FA_PEN " Edit", ImVec2(row1BtnW, 0))) {
    editDialog_.open(*ctx.map, selectedHouseId_);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      hasHouse ? "Edit selected house properties"
               : (hasMap ? "Select a house to edit"
                         : "Load a map to edit houses"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasHouse);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(row1BtnW, 0))) {
    requestDeleteHouse(ctx, selectedHouseId_);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      hasHouse ? "Delete selected house and clear its tiles"
               : (hasMap ? "Select a house to remove"
                         : "Load a map to remove houses"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  const bool canPaint =
      hasHouse && ctx.brushController != nullptr && ctx.modeCoordinator != nullptr;
  auto renderToggle = [&](const char *label, bool active, const char *enabledTip,
                          const char *needHouseTip, bool exitMode) {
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
    ImGui::BeginDisabled(!canPaint);
    if (ImGui::Button(label, ImVec2(row2BtnW, 0))) {
      selectHouse(ctx, selectedHouseId_, true, exitMode);
    }
    ImGui::EndDisabled();
    if (pushed > 0) {
      ImGui::PopStyleColor(pushed);
    }
    const char *tip = canPaint
                          ? enabledTip
                          : (!hasMap ? "Load a map first"
                                     : (!hasHouse ? needHouseTip
                                                  : "Brush controller unavailable"));
    Utils::SetTooltipOnHover(tip, ImGuiHoveredFlags_AllowWhenDisabled);
  };

  renderToggle(ICON_FA_PAINTBRUSH " House tiles",
               isHouseBrushActive(ctx.brushController),
               "Paint tiles belonging to the selected house",
               "Select a house to paint its tiles", false);
  ImGui::SameLine();
  renderToggle(ICON_FA_DOOR_OPEN " Select exit",
               isHouseExitBrushActive(ctx.brushController),
               "Place the exit door position for the selected house",
               "Select a house to set its exit", true);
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
}

} // namespace MapEditor::UI
