#include "UI/Windows/Palettes/TownPaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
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

bool isValidPos(const Domain::Position &pos) noexcept {
  return pos.x > 0 && pos.y > 0;
}

bool isSetTempleActiveFor(const Brushes::BrushController *bc,
                          uint32_t townId) noexcept {
  if (!bc || townId == 0) {
    return false;
  }
  const auto *tb = bc->getTownTempleBrush();
  return tb && !tb->isPickMode() && bc->isCurrentBrush(tb) &&
         tb->getTownId() == townId;
}

} // namespace

const char *TownPaletteView::icon() const noexcept { return ICON_FA_CITY; }

void TownPaletteView::onActivated(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) {
    lastBrushController_ = ctx.brushController;
    if (ctx.brushController->hasBrush() &&
        ctx.brushController->getCurrentBrush() !=
            ctx.brushController->getTownTempleBrush()) {
      ctx.brushController->clearBrush();
    }
  }
}

void TownPaletteView::onMapSessionChanged() {
  selectedTownId_ = 0;
  pendingDeleteTownId_ = 0;
  editDialog_.reset(lastBrushController_);
  deleteConfirm_.reset();
}

void TownPaletteView::saveMapSessionState(
    Domain::MapBrushSessionState &out) const {
  if (selectedTownId_ != 0) {
    out.town_id = selectedTownId_;
  }
}

void TownPaletteView::restoreMapSessionState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  if (map && state.town_id != 0 && map->getTown(state.town_id) != nullptr) {
    selectedTownId_ = state.town_id;
  } else {
    selectedTownId_ = 0;
  }
}

void TownPaletteView::onSessionUnbound() {
  onMapSessionChanged();
  lastBrushController_ = nullptr;
}

void TownPaletteView::activateSetTemple(const HardcodedPaletteContext &ctx,
                                        uint32_t townId) {
  if (!ctx.map || !ctx.brushController) {
    return;
  }
  const auto *town = ctx.map->getTown(townId);
  if (!town) {
    return;
  }
  selectedTownId_ = townId;
  if (auto *tb = ctx.brushController->getTownTempleBrush()) {
    tb->setTownId(town->id, town->name);
    ctx.brushController->activateTownTempleBrush();
    if (ctx.onNotify) {
      ctx.onNotify(0, std::format("Click a ground tile to set temple for '{}' (Esc/Right-click to cancel).",
                                  town->name));
    }
  }
}

void TownPaletteView::requestDeleteTown(const HardcodedPaletteContext &ctx,
                                        uint32_t townId) {
  if (!ctx.map) {
    return;
  }
  const auto *town = ctx.map->getTown(townId);
  if (!town) {
    return;
  }
  pendingDeleteTownId_ = townId;
  const size_t houseCount = ctx.map->countHousesForTown(townId);
  std::string msg = std::format("Delete town '{}' (#{})?", town->name, town->id);
  if (houseCount > 0) {
    msg += std::format("\n{} house(s) will be reassigned to No Town.", houseCount);
  }
  deleteConfirm_.show("Delete Town", msg, ICON_FA_TRASH " Delete", true);
}

void TownPaletteView::renderControls(const HardcodedPaletteContext & /*ctx*/,
                                     bool /*horizontal*/) {
  renderEntityListToolbar("##town_tb", sortMode_, filterBuffer_,
                          sizeof(filterBuffer_));
}

void TownPaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                 bool /*horizontal*/) {
  if (ctx.brushController) {
    lastBrushController_ = ctx.brushController;
  }
  if (!ctx.map) {
    ImGui::TextDisabled(ICON_FA_CITY " Load a map to view towns");
    return;
  }

  const std::string_view needle = trimAsciiWhitespace(filterBuffer_);
  std::vector<const Domain::ChunkedMap::Town *> filtered;
  const auto &towns = ctx.map->getTowns();
  filtered.reserve(towns.size());
  for (const auto &town : towns) {
    if (!needle.empty()) {
      const std::string idStr = std::to_string(town.id);
      if (!containsInsensitive(town.name, needle) &&
          idStr.find(needle) == std::string::npos) {
        continue;
      }
    }
    filtered.push_back(&town);
  }
  std::sort(filtered.begin(), filtered.end(),
            [this](const auto *a, const auto *b) {
              if (sortMode_ == EntitySortMode::DefaultAsc) {
                return a->id < b->id;
              }
              const int cmp = compareInsensitive(a->name, b->name);
              if (cmp != 0) {
                return (sortMode_ == EntitySortMode::AlphaAsc) ? (cmp < 0)
                                                               : (cmp > 0);
              }
              return a->id < b->id;
            });

  const PaletteSlotColors colors = resolvePaletteSlotColors();
  const float cardH = paletteEntityCardHeight();

  if (ImGui::BeginChild("##TownList", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
    if (filtered.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_CITY " No towns found");
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float availW = std::max(32.0f, ImGui::GetContentRegionAvail().x);
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(filtered.size()), cardH + 2.0f);
      while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          const auto *town = filtered[static_cast<size_t>(i)];
          const bool validTemple = isValidPos(town->temple_position);
          const size_t houseCount = ctx.map->countHousesForTown(town->id);
          ImGui::PushID(static_cast<int>(town->id));
          const ImVec2 cMin = ImGui::GetCursorScreenPos();
          const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
          ImGui::InvisibleButton("##town_card", ImVec2(availW, cardH));
          const bool hovered = ImGui::IsItemHovered();
          if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            selectedTownId_ = town->id;
          }
          if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
              validTemple && ctx.onNavigateToPosition) {
            ctx.onNavigateToPosition(town->temple_position);
          }
          if (ImGui::BeginPopupContextItem("##town_ctx")) {
            if (ImGui::MenuItem("Go to Temple", nullptr, false,
                                validTemple && ctx.onNavigateToPosition != nullptr)) {
              ctx.onNavigateToPosition(town->temple_position);
            }
            if (ImGui::MenuItem("Set Temple Position", nullptr, false,
                                ctx.brushController != nullptr)) {
              activateSetTemple(ctx, town->id);
            }
            if (ImGui::MenuItem("Copy Position", nullptr, false, validTemple)) {
              const std::string text = std::format(
                  "[{}, {}, {}]", town->temple_position.x,
                  town->temple_position.y, town->temple_position.z);
              ImGui::SetClipboardText(text.c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Edit Town...")) {
              selectedTownId_ = town->id;
              editDialog_.openEdit(*ctx.map, town->id);
            }
            if (ImGui::MenuItem("Delete Town...")) {
              selectedTownId_ = town->id;
              requestDeleteTown(ctx, town->id);
            }
            ImGui::EndPopup();
          }

          const std::string idxText = std::format("#{}", i + 1);
          const std::string title =
              town->name.empty() ? std::format("Town {}", town->id) : town->name;
          const std::string subtitle =
              validTemple
                  ? std::format("Temple: [{}, {}, {}]", town->temple_position.x,
                                town->temple_position.y,
                                town->temple_position.z)
                  : std::string("Temple: Not set");
          const std::string rightMeta = std::format(
              "({} {})", houseCount, houseCount == 1 ? "house" : "houses");

          drawPaletteEntityCard(
              dl,
              PaletteEntityCardSpec{
                  .minPos = cMin,
                  .maxPos = cMax,
                  .indexText = idxText,
                  .indicator = Core::TileIndicatorType::TownTemple,
                  .title = title,
                  .subtitle = subtitle,
                  .rightBadge = rightMeta,
                  .selected = (selectedTownId_ == town->id),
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

float TownPaletteView::footerHeight(
    const HardcodedPaletteContext & /*ctx*/) const noexcept {
  const float h = (ImGui::GetCurrentContext() != nullptr)
                      ? ImGui::GetFrameHeight()
                      : 22.0f;
  const float sp = (ImGui::GetCurrentContext() != nullptr)
                       ? ImGui::GetStyle().ItemSpacing.y
                       : 4.0f;
  return h * 2.0f + sp * 2.0f + 2.0f;
}

void TownPaletteView::renderFooter(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) {
    lastBrushController_ = ctx.brushController;
  }
  const bool hasMap = (ctx.map != nullptr);
  const bool hasTown = hasMap && selectedTownId_ != 0 &&
                       ctx.map->getTown(selectedTownId_) != nullptr;
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float btnW =
      std::max(40.0f, (ImGui::GetContentRegionAvail().x - gap) / 2.0f);

  ImGui::Separator();

  ImGui::BeginDisabled(!hasMap);
  if (ImGui::Button(ICON_FA_CIRCLE_PLUS " Add", ImVec2(btnW, 0))) {
    editDialog_.openCreate(*ctx.map);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Add a new town");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasTown);
  if (ImGui::Button(ICON_FA_PEN " Edit", ImVec2(btnW, 0))) {
    editDialog_.openEdit(*ctx.map, selectedTownId_);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Edit selected town");
  }

  ImGui::BeginDisabled(!hasTown);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(btnW, 0))) {
    requestDeleteTown(ctx, selectedTownId_);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Delete selected town");
  }

  ImGui::SameLine();
  const bool activeSet = isSetTempleActiveFor(ctx.brushController, selectedTownId_);
  int pushed = 0;
  if (activeSet) {
    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          SemanticColors::Lighten(accent, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          SemanticColors::AccentButtonText(accent));
    pushed = 3;
  }
  ImGui::BeginDisabled(!hasTown || !ctx.brushController);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Set Temple", ImVec2(btnW, 0))) {
    activateSetTemple(ctx, selectedTownId_);
  }
  ImGui::EndDisabled();
  if (pushed > 0) {
    ImGui::PopStyleColor(pushed);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Click a ground tile on the map to set temple position");
  }
}

void TownPaletteView::renderModals(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) {
    lastBrushController_ = ctx.brushController;
  }
  const auto editRes =
      editDialog_.render(ctx.map, ctx.history, ctx.brushController, ctx.onNotify);
  if (editRes.saved) {
    selectedTownId_ = editRes.townId;
    if (ctx.onMapModified) {
      ctx.onMapModified();
    }
  }

  if (deleteConfirm_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && pendingDeleteTownId_ != 0) {
    const uint32_t delId = pendingDeleteTownId_;
    pendingDeleteTownId_ = 0;
    if (ctx.history) {
      ctx.history->beginOperation("Delete town",
                                  Domain::History::ActionType::Delete);
      ctx.history->recordTownBefore(ctx.map, delId);
      for (uint32_t hid : ctx.map->getHouseIdsForTown(delId)) {
        ctx.history->recordHouseBefore(ctx.map, hid);
      }
    }
    ctx.map->detachHousesFromTown(delId);
    ctx.map->removeTown(delId);
    if (ctx.history) {
      ctx.history->endOperation(ctx.map);
    }
    if (ctx.brushController) {
      if (auto *tb = ctx.brushController->getTownTempleBrush();
          tb && !tb->isPickMode() && tb->getTownId() == delId) {
        const bool wasActive = ctx.brushController->isCurrentBrush(tb);
        tb->setTownId(0);
        if (wasActive) {
          ctx.brushController->clearBrush();
        }
      }
    }
    if (selectedTownId_ == delId) {
      selectedTownId_ = 0;
    }
    if (ctx.onMapModified) {
      ctx.onMapModified();
    }
  }
}

} // namespace MapEditor::UI
