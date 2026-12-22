#include "UI/Windows/Palettes/HousePaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/HouseMetrics.h"
#include "Domain/MapBrushSessionState.h"
#include "UI/Core/Theme.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {
namespace {

bool containsInsensitive(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) {
    return true;
  }
  auto it = std::search(haystack.begin(), haystack.end(), needle.begin(),
                        needle.end(), [](char a, char b) {
                          return std::tolower(static_cast<unsigned char>(a)) ==
                                 std::tolower(static_cast<unsigned char>(b));
                        });
  return it != haystack.end();
}

int compareInsensitive(std::string_view a, std::string_view b) {
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb) {
      return (ca < cb) ? -1 : 1;
    }
  }
  if (a.size() != b.size()) {
    return (a.size() < b.size()) ? -1 : 1;
  }
  return 0;
}

bool hasValidPos(const Domain::Position &pos) noexcept {
  return pos.x > 0 && pos.y > 0;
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
  if (ctx.brushController && ctx.brushController->hasBrush()) {
    ctx.brushController->clearBrush();
  }
}

void HousePaletteView::onMapSessionChanged() {
  filterBuffer_[0] = '\0';
  selectedTownFilter_ = -1;
  selectedHouseId_ = 0;
  pendingDeleteHouseId_ = 0;
  houseExitMode_ = false;
  pendingActiveHouseReset_ = true;
  editDialog_.reset();
  deleteConfirm_.reset();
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
    if (activateBrush && houseId != 0) {
      if (exitMode) {
        ctx.brushController->activateHouseExitBrush();
      } else {
        ctx.brushController->activateHouseBrush();
      }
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
            town->name.empty() ? std::format("Town {}", town->id) : town->name;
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

  renderEntityListToolbar("##house_tb", sortMode_, filterBuffer_,
                          sizeof(filterBuffer_));
}

void HousePaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                  bool /*horizontal*/) {
  if (!ctx.map) {
    ImGui::TextDisabled(ICON_FA_HOUSE " Load a map to view houses");
    return;
  }

  const std::string_view needle = trimAsciiWhitespace(filterBuffer_);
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
      if (!containsInsensitive(housePtr->name, needle) &&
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
              const std::string_view na = a->name;
              const std::string_view nb = b->name;
              const int cmp = compareInsensitive(na, nb);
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
          const Domain::House *house = filtered[static_cast<size_t>(i)];
          ImGui::PushID(static_cast<int>(house->id));
          const ImVec2 cMin = ImGui::GetCursorScreenPos();
          const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
          ImGui::InvisibleButton("##house_card", ImVec2(availW, cardH));
          const bool hovered = ImGui::IsItemHovered();
          if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            const bool keepExit =
                ctx.brushController && ctx.brushController->getCurrentBrush() &&
                ctx.brushController->getCurrentBrush()->getType() ==
                    Brushes::BrushType::HouseExit;
            selectHouse(ctx, house->id, true, keepExit);
          }
          if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
              ctx.onNavigateToPosition) {
            if (hasValidPos(house->entry_position)) {
              ctx.onNavigateToPosition(house->entry_position);
            } else if (!house->tiles.empty()) {
              ctx.onNavigateToPosition(house->tiles.front());
            }
          }
          if (ImGui::BeginPopupContextItem("##house_ctx")) {
            if (ImGui::MenuItem("Go to Exit", nullptr, false,
                                hasValidPos(house->entry_position) &&
                                    ctx.onNavigateToPosition != nullptr)) {
              ctx.onNavigateToPosition(house->entry_position);
            }
            if (ImGui::MenuItem("Go to House Tile", nullptr, false,
                                !house->tiles.empty() &&
                                    ctx.onNavigateToPosition != nullptr)) {
              ctx.onNavigateToPosition(house->tiles.front());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Edit House...")) {
              selectHouse(ctx, house->id, false);
              editDialog_.open(*ctx.map, house->id);
            }
            if (ImGui::MenuItem("Set House Exit")) {
              selectHouse(ctx, house->id, true, true);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete House...")) {
              selectHouse(ctx, house->id, false);
              requestDeleteHouse(ctx, house->id);
            }
            ImGui::EndPopup();
          }

          const std::string idxText = std::format("#{}", i + 1);
          const std::string subId = std::format("ID: {}", house->id);
          const std::string formattedRent = formatWithCommas(house->rent);
          const std::string subRent =
              std::format("Rent: {} gp", formattedRent);
          const size_t walkableSqm = getCachedSqm(*ctx.map, *house);
          const std::string rightMeta = std::format("({} sqm)", walkableSqm);

          if (hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            ImGui::BeginTooltip();
            const std::string tipTitle = std::format(
                "{} {} (#{})", house->is_guildhall ? "[GH]" : "[House]",
                house->name.empty() ? "Unnamed House" : house->name, house->id);
            ImGui::TextUnformatted(tipTitle.c_str());
            std::string townName = "No Town";
            if (house->town_id > 0) {
              if (const auto *town = ctx.map->getTown(house->town_id)) {
                townName = town->name.empty()
                               ? std::format("Town {}", town->id)
                               : town->name;
              } else {
                townName = std::format("Town {} (missing)", house->town_id);
              }
            }
            const std::string townLine = std::format("Town: {}", townName);
            ImGui::TextUnformatted(townLine.c_str());
            const std::string sizeLine =
                (house->tiles.size() != walkableSqm)
                    ? std::format("Size: {} sqm ({} tiles)", walkableSqm,
                                  house->tiles.size())
                    : std::format("Size: {} sqm", walkableSqm);
            ImGui::TextUnformatted(sizeLine.c_str());
            const std::string rentLine =
                std::format("Rent: {} gp", formattedRent);
            ImGui::TextUnformatted(rentLine.c_str());
            if (house->beds >= 0) {
              const std::string bedsLine = std::format("Beds: {}", house->beds);
              ImGui::TextUnformatted(bedsLine.c_str());
            }
            if (hasValidPos(house->entry_position)) {
              const std::string exitLine = std::format(
                  "Exit: ({}, {}, {})", house->entry_position.x,
                  house->entry_position.y, house->entry_position.z);
              ImGui::TextUnformatted(exitLine.c_str());
            } else {
              ImGui::TextDisabled("Exit: Not set");
            }
            ImGui::Separator();
            ImGui::TextDisabled(
                "Double-click to go to house | Right-click for actions");
            ImGui::EndTooltip();
          }

          drawPaletteEntityCard(
              dl,
              PaletteEntityCardSpec{
                  .minPos = cMin,
                  .maxPos = cMax,
                  .indexText = idxText,
                  .indicator = house->is_guildhall
                                   ? Core::TileIndicatorType::GuildHall
                                   : Core::TileIndicatorType::House,
                  .title = house->name,
                  .subtitle = subId,
                  .subtitleColor = idCol,
                  .subtitleSecond = subRent,
                  .subtitleSecondColor = rentCol,
                  .rightBadge = rightMeta,
                  .selected = (selectedHouseId_ == house->id),
                  .hovered = hovered,
              },
              colors);
          ImGui::PopID();
        }
      }
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI
