#include "TfsZonePanelView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "UI/Panels/Zones/ZoneClusterHelpers.h"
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

std::string_view TfsZonePanelView::systemId() const noexcept {
  return Domain::ZoneSystems::kTfs;
}

std::string_view TfsZonePanelView::displayName() const noexcept {
  return "TFS Zones";
}

std::unique_ptr<IZonePanelView> TfsZonePanelView::clone() const {
  return std::make_unique<TfsZonePanelView>();
}

void TfsZonePanelView::onSessionUnbound() {
  expandedZones_.clear();
  selectedClusterIndex_ = -1;
  feedbackOwner_.cancelPending();
}

void TfsZonePanelView::selectZoneId(const ZonePanelContext &ctx,
                                    uint16_t &activeZoneId, uint16_t zoneId,
                                    bool activateBrush) {
  activeZoneId = zoneId;
  if (ctx.brushController) {
    if (auto *zb = ctx.brushController->getZoneBrush()) {
      zb->setZoneId(zoneId,
                    zoneId == 0 ? std::string("Clear Zones")
                                : std::format("Zone {}", zoneId));
      if (activateBrush) {
        if (ctx.modeCoordinator) {
          ctx.modeCoordinator->activateBrush(
              zb, Core::BrushActivationReason::UserPick);
        }
      } else if (ctx.brushController->isCurrentBrush(zb)) {
        ctx.brushController->refreshPreviewProvider();
      }
    }
  }
  if (ctx.onActiveZoneChanged) {
    ctx.onActiveZoneChanged(zoneId);
  }
}

void TfsZonePanelView::requestClearZone(const ZonePanelContext &ctx,
                                        uint16_t zoneId) {
  if (!ctx.map || zoneId == 0 || !ctx.feedbackSink) {
    return;
  }
  const auto *store = ctx.map->getTfsZoneStore();
  if (!store) {
    return;
  }
  feedbackOwner_.cancelPending();
  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedbackSink,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = Core::UserFeedback::Severity::Warning,
          .title = "Clear TFS Zone",
          .message = std::format("Remove Zone #{} from all {} tile(s)?",
                                 zoneId, store->getTileCount(zoneId)),
          .source = "TfsZones",
          .owner_token = feedbackOwner_.token(),
          .confirm_label = "Clear",
          .confirm_icon = ICON_FA_TRASH,
          .confirm_emphasis =
              Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, ctx, zoneId]() { executeClearZone(ctx, zoneId); },
          .cancel_icon = ICON_FA_XMARK,
      });
}

void TfsZonePanelView::executeClearZone(const ZonePanelContext &ctx,
                                        uint16_t delId) {
  if (!ctx.map || delId == 0) {
    return;
  }
  if (auto *store = ctx.map->getTfsZoneStore()) {
    if (ctx.history) {
      ctx.history->beginOperation("Clear TFS zone",
                                  Domain::History::ActionType::Delete);
      const auto &posSet = store->getPositionsForZone(delId);
      std::vector<Domain::Position> affected(posSet.begin(), posSet.end());
      ctx.history->recordZonePositionsBefore(ctx.map, affected);
    }
    if (store->removeZoneFromAllTiles(delId) > 0) {
      ctx.map->markChanged();
      expandedZones_.erase(delId);
      selectedClusterIndex_ = -1;
      if (ctx.history) ctx.history->endOperation(ctx.map);
      if (ctx.onMapModified) ctx.onMapModified();
    } else if (ctx.history) {
      ctx.history->cancelOperation();
    }
  }
}

void TfsZonePanelView::renderControls(const ZonePanelContext &ctx,
                                      uint16_t &activeZoneId) {
  const float h = ImGui::GetFrameHeight();
  int idVal = static_cast<int>(activeZoneId);
  ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - h - 4.0f));
  if (ImGui::InputInt("##tfs_zone_id", &idVal)) {
    idVal = std::clamp(idVal, 0, 65535);
    selectZoneId(ctx, activeZoneId, static_cast<uint16_t>(idVal), false);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("TFS Zone ID (1..65535, or 0 to erase all zones on painted tiles)");
  }
  ImGui::SameLine(0.0f, 4.0f);
  const char *btnIcon =
      (activeZoneId == 0) ? ICON_FA_ERASER "##tfs_act" : ICON_FA_PAINTBRUSH "##tfs_act";
  const bool canActivate =
      ctx.brushController != nullptr && ctx.modeCoordinator != nullptr;
  ImGui::BeginDisabled(!canActivate);
  if (ImGui::Button(btnIcon, ImVec2(h, h))) {
    selectZoneId(ctx, activeZoneId, activeZoneId, true);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      canActivate
          ? (activeZoneId == 0
                 ? "Activate Zone Eraser brush (clears all zone IDs)"
                 : "Activate Zone Brush for selected ID")
          : "Brush controller unavailable",
      ImGuiHoveredFlags_AllowWhenDisabled);

  const auto tb = renderEntityListToolbar(
      "##tfs_zone_tb", sortMode_, filterBuffer_.data(), filterBuffer_.size(),
      EntityListToolbarConfig{.showExpandCollapse = true,
                              .searchHint = "Filter ID / area..."});
  if (tb.expandAllClicked) {
    expandAllPending_ = true;
  }
  if (tb.collapseAllClicked) {
    collapseAllPending_ = true;
  }
}

void TfsZonePanelView::renderClusterRow(
    const ZonePanelContext &ctx, uint16_t &activeZoneId, uint16_t zid,
    const Domain::CachedZoneCluster &cl, size_t k,
    const Domain::ZoneColor &color, ImDrawList *dl, float availW, float cardH,
    const PaletteSlotColors &colors) {
  ImGui::PushID(static_cast<int>(k) + 100000);
  const ImVec2 aMin = ImGui::GetCursorScreenPos();
  const ImVec2 aMax(aMin.x + availW, aMin.y + cardH);
  ImGui::InvisibleButton("##tfs_area", ImVec2(availW, cardH));
  const bool aHov = ImGui::IsItemHovered();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    selectedClusterIndex_ = static_cast<int>(k);
    selectZoneId(ctx, activeZoneId, zid, true);
  }
  if (aHov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      ctx.onNavigateToPosition) {
    ctx.onNavigateToPosition(cl.anchor);
  }
  if (ImGui::BeginPopupContextItem("##tfs_area_ctx")) {
    if (ImGui::MenuItem("Go To", nullptr, false,
                        ctx.onNavigateToPosition != nullptr)) {
      ctx.onNavigateToPosition(cl.anchor);
    }
    if (ImGui::MenuItem("Copy Position")) {
      const std::string text =
          std::format("[{}, {}, {}]", cl.anchor.x, cl.anchor.y, cl.anchor.z);
      ImGui::SetClipboardText(text.c_str());
    }
    ImGui::EndPopup();
  }

  const std::string aIdx = std::format("#{}", k + 1);
  const std::string aTitle = std::format("Area #{}", k + 1);
  const std::string aSub =
      std::format("[{}, {}, {}]", cl.anchor.x, cl.anchor.y, cl.anchor.z);
  const std::string aMeta = std::format(
      "({} {})", cl.tile_count, cl.tile_count == 1 ? "tile" : "tiles");

  drawPaletteEntityCard(
      dl,
      PaletteEntityCardSpec{
          .minPos = aMin,
          .maxPos = aMax,
          .indexText = aIdx,
          .useCustomBadge = true,
          .customR = color.r,
          .customG = color.g,
          .customB = color.b,
          .customFullLabel = "zone",
          .customShortLabel = "z",
          .title = aTitle,
          .subtitle = aSub,
          .rightBadge = aMeta,
          .indentPx = 22.0f,
          .selected = (activeZoneId == zid &&
                       selectedClusterIndex_ == static_cast<int>(k)),
          .hovered = aHov,
      },
      colors);
  ImGui::PopID();
}

void TfsZonePanelView::renderZoneRow(
    const ZonePanelContext &ctx, uint16_t &activeZoneId, uint16_t zid,
    bool headerMatched, const std::vector<Domain::CachedZoneCluster> &clusters,
    size_t tileCount, std::string_view needle, ImDrawList *dl, float availW,
    float cardH, const PaletteSlotColors &colors) {
  const auto color = Domain::TileZoneStoreBase::colorForId(zid);
  const bool isExpanded =
      !clusters.empty() && (expandedZones_.contains(zid) || !needle.empty());

  ImGui::PushID(static_cast<int>(zid));
  const ImVec2 cMin = ImGui::GetCursorScreenPos();
  const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
  ImGui::InvisibleButton("##tfs_card", ImVec2(availW, cardH));
  const bool hovered = ImGui::IsItemHovered();
  const auto chev = paletteEntityCardChevronRect(cMin, cMax, 0.0f);

  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    if (!clusters.empty() &&
        ZoneClusterHelpers::pointInRect(ImGui::GetIO().MousePos, chev.minPos,
                                        chev.maxPos)) {
      if (isExpanded) {
        expandedZones_.erase(zid);
      } else {
        expandedZones_.insert(zid);
      }
    } else {
      selectedClusterIndex_ = -1;
      selectZoneId(ctx, activeZoneId, zid, true);
    }
  }
  if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      !clusters.empty() && ctx.onNavigateToPosition &&
      !ZoneClusterHelpers::pointInRect(ImGui::GetIO().MousePos, chev.minPos,
                                       chev.maxPos)) {
    ctx.onNavigateToPosition(ZoneClusterHelpers::largestClusterAnchor(clusters));
  }
  if (ImGui::BeginPopupContextItem("##tfs_ctx")) {
    if (ImGui::MenuItem("Select Zone Brush")) {
      selectedClusterIndex_ = -1;
      selectZoneId(ctx, activeZoneId, zid, true);
    }
    if (ImGui::MenuItem("Go to Largest Area", nullptr, false,
                        !clusters.empty() &&
                            ctx.onNavigateToPosition != nullptr)) {
      ctx.onNavigateToPosition(
          ZoneClusterHelpers::largestClusterAnchor(clusters));
    }
    if (!clusters.empty() &&
        ImGui::MenuItem(isExpanded ? "Collapse Areas" : "Expand Areas")) {
      if (isExpanded) {
        expandedZones_.erase(zid);
      } else {
        expandedZones_.insert(zid);
      }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Clear Zone...")) {
      requestClearZone(ctx, zid);
    }
    ImGui::EndPopup();
  }

  const std::string idxText = std::format("#{}", zid);
  const std::string title = std::format("Zone {}", zid);
  const std::string subtitle = std::format(
      "({} {})", clusters.size(), clusters.size() == 1 ? "area" : "areas");
  const std::string rightMeta =
      std::format("({} {})", tileCount, tileCount == 1 ? "tile" : "tiles");

  drawPaletteEntityCard(
      dl,
      PaletteEntityCardSpec{
          .minPos = cMin,
          .maxPos = cMax,
          .indexText = idxText,
          .useCustomBadge = true,
          .customR = color.r,
          .customG = color.g,
          .customB = color.b,
          .customFullLabel = "zone",
          .customShortLabel = "z",
          .title = title,
          .subtitle = subtitle,
          .rightBadge = rightMeta,
          .showChevron = !clusters.empty(),
          .expanded = isExpanded,
          .selected = (activeZoneId == zid && selectedClusterIndex_ == -1),
          .hovered = hovered,
      },
      colors);

  if (isExpanded) {
    for (size_t k = 0; k < clusters.size(); ++k) {
      if (!needle.empty() && !headerMatched &&
          !ZoneClusterHelpers::clusterMatchesFilter(clusters[k], k, needle)) {
        continue;
      }
      renderClusterRow(ctx, activeZoneId, zid, clusters[k], k, color, dl,
                       availW, cardH, colors);
    }
  }
  ImGui::PopID();
}

void TfsZonePanelView::renderBody(const ZonePanelContext &ctx,
                                  uint16_t &activeZoneId) {
  auto *store = ctx.map ? ctx.map->getTfsZoneStore() : nullptr;
  if (!store) {
    ImGui::TextDisabled("TFS zone store is not active on this map.");
    return;
  }

  struct FilteredTfsZone {
    uint16_t id = 0;
    bool headerMatched = true;
  };
  const std::string_view needle = MapEditor::Utils::trimAsciiWhitespace(filterBuffer_.data());
  std::vector<FilteredTfsZone> filtered;
  for (uint16_t zid : store->getUsedZoneIds()) {
    bool headerMatched = true;
    if (!needle.empty()) {
      const std::string idStr = std::to_string(zid);
      const std::string zoneLabel = std::format("Zone {}", zid);
      headerMatched = MapEditor::Utils::containsInsensitive(zoneLabel, needle) ||
                      idStr.find(needle) != std::string::npos;
      if (!headerMatched && !ZoneClusterHelpers::anyClusterMatchesFilter(
                                store->getClustersForZone(zid), needle)) {
        continue;
      }
    }
    filtered.push_back(FilteredTfsZone{zid, headerMatched});
  }
  if (sortMode_ == EntitySortMode::AlphaDesc) {
    std::sort(filtered.begin(), filtered.end(),
              [](const FilteredTfsZone &a, const FilteredTfsZone &b) {
                return a.id > b.id;
              });
  } else {
    std::sort(filtered.begin(), filtered.end(),
              [](const FilteredTfsZone &a, const FilteredTfsZone &b) {
                return a.id < b.id;
              });
  }

  if (collapseAllPending_) {
    expandedZones_.clear();
    collapseAllPending_ = false;
  }
  if (expandAllPending_) {
    for (const auto &entry : filtered) {
      if (!store->getClustersForZone(entry.id).empty()) {
        expandedZones_.insert(entry.id);
      }
    }
    expandAllPending_ = false;
  }

  const PaletteSlotColors colors = resolvePaletteSlotColors();
  const float cardH = paletteEntityCardHeight();

  if (ImGui::BeginChild("##TfsZoneList", ImVec2(0, 0),
                        ImGuiChildFlags_Borders)) {
    if (filtered.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_VECTOR_SQUARE " No tiles assigned yet");
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float availW = std::max(32.0f, ImGui::GetContentRegionAvail().x);
      for (const auto &entry : filtered) {
        renderZoneRow(ctx, activeZoneId, entry.id, entry.headerMatched,
                      store->getClustersForZone(entry.id),
                      store->getTileCount(entry.id), needle, dl, availW, cardH,
                      colors);
      }
    }
  }
  ImGui::EndChild();
}

float TfsZonePanelView::footerHeight() const noexcept {
  const float h = (ImGui::GetCurrentContext() != nullptr)
                      ? ImGui::GetFrameHeight()
                      : 22.0f;
  const float sp = (ImGui::GetCurrentContext() != nullptr)
                       ? ImGui::GetStyle().ItemSpacing.y
                       : 4.0f;
  return h + sp + 2.0f;
}

void TfsZonePanelView::renderFooter(const ZonePanelContext &ctx,
                                    uint16_t &activeZoneId) {
  const auto *store = ctx.map ? ctx.map->getTfsZoneStore() : nullptr;
  const bool hasZone = store != nullptr && activeZoneId != 0 &&
                       store->getTileCount(activeZoneId) > 0;
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float btnW =
      std::max(40.0f, (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f);

  ImGui::Separator();

  const bool canBrush =
      ctx.brushController != nullptr && ctx.modeCoordinator != nullptr &&
      store != nullptr;

  ImGui::BeginDisabled(!canBrush);
  if (ImGui::Button(ICON_FA_PAINTBRUSH " Paint", ImVec2(btnW, 0))) {
    const uint16_t paintId = (activeZoneId == 0) ? 1 : activeZoneId;
    selectZoneId(ctx, activeZoneId, paintId, true);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      canBrush ? "Paint the selected TFS zone ID"
               : (store == nullptr ? "TFS zone store is not active on this map"
                                   : "Brush controller unavailable"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!canBrush);
  if (ImGui::Button(ICON_FA_ERASER " Erase (0)", ImVec2(btnW, 0))) {
    selectZoneId(ctx, activeZoneId, 0, true);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      canBrush
          ? "Activate zone eraser (clears all zone IDs from painted tiles)"
          : (store == nullptr ? "TFS zone store is not active on this map"
                              : "Brush controller unavailable"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_TRASH " Clear", ImVec2(btnW, 0))) {
    requestClearZone(ctx, activeZoneId);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      hasZone
          ? "Remove selected zone ID from all tiles"
          : (store == nullptr
                 ? "TFS zone store is not active on this map"
                 : (activeZoneId == 0
                        ? "Select a non-zero zone ID with painted tiles to clear"
                        : "Selected zone has no painted tiles to clear")),
      ImGuiHoveredFlags_AllowWhenDisabled);
}

void TfsZonePanelView::renderModals(const ZonePanelContext & /*ctx*/,
                                    uint16_t & /*activeZoneId*/) {}

} // namespace MapEditor::UI
