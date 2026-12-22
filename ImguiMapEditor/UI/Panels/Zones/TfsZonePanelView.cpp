#include "TfsZonePanelView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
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

bool pointInRect(ImVec2 p, ImVec2 rMin, ImVec2 rMax) noexcept {
  return p.x >= rMin.x && p.x <= rMax.x && p.y >= rMin.y && p.y <= rMax.y;
}

Domain::Position largestClusterAnchor(
    const std::vector<Domain::CachedZoneCluster> &clusters) noexcept {
  const auto it = std::max_element(
      clusters.begin(), clusters.end(),
      [](const auto &a, const auto &b) { return a.tile_count < b.tile_count; });
  return it->anchor;
}

bool clusterMatchesFilter(const Domain::CachedZoneCluster &cl, size_t idx,
                          std::string_view needle) {
  const std::string areaLabel = std::format("Area #{}", idx + 1);
  const std::string areaShort = std::format("area {}", idx + 1);
  const std::string coords =
      std::format("[{}, {}, {}]", cl.anchor.x, cl.anchor.y, cl.anchor.z);
  return containsInsensitive(areaLabel, needle) ||
         containsInsensitive(areaShort, needle) ||
         containsInsensitive(coords, needle);
}

bool anyClusterMatchesFilter(
    const std::vector<Domain::CachedZoneCluster> &clusters,
    std::string_view needle) {
  for (size_t k = 0; k < clusters.size(); ++k) {
    if (clusterMatchesFilter(clusters[k], k, needle)) {
      return true;
    }
  }
  return false;
}

} // namespace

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
  pendingClearZoneId_ = 0;
  clearConfirm_.reset();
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
        ctx.brushController->activateZoneBrush();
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
  if (!ctx.map || zoneId == 0) {
    return;
  }
  const auto *store = ctx.map->getTfsZoneStore();
  if (!store) {
    return;
  }
  pendingClearZoneId_ = zoneId;
  const std::string msg =
      std::format("Remove Zone #{} from all {} tile(s)?", zoneId,
                  store->getTileCount(zoneId));
  clearConfirm_.show("Clear TFS Zone", msg, ICON_FA_TRASH " Clear");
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
  ImGui::BeginDisabled(!ctx.brushController);
  if (ImGui::Button(btnIcon, ImVec2(h, h))) {
    selectZoneId(ctx, activeZoneId, activeZoneId, true);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(activeZoneId == 0
                          ? "Activate Zone Eraser brush (clears all zone IDs)"
                          : "Activate Zone Brush for selected ID");
  }

  const auto tb = renderEntityListToolbar(
      "##tfs_zone_tb", sortMode_, filterBuffer_, sizeof(filterBuffer_),
      EntityListToolbarConfig{.showExpandCollapse = true,
                              .searchHint = "Filter ID / area..."});
  if (tb.expandAllClicked) {
    expandAllPending_ = true;
  }
  if (tb.collapseAllClicked) {
    collapseAllPending_ = true;
  }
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
  const std::string_view needle = trimAsciiWhitespace(filterBuffer_);
  std::vector<FilteredTfsZone> filtered;
  for (uint16_t zid : store->getUsedZoneIds()) {
    bool headerMatched = true;
    if (!needle.empty()) {
      const std::string idStr = std::to_string(zid);
      const std::string zoneLabel = std::format("Zone {}", zid);
      headerMatched = containsInsensitive(zoneLabel, needle) ||
                      idStr.find(needle) != std::string::npos;
      if (!headerMatched &&
          !anyClusterMatchesFilter(store->getClustersForZone(zid), needle)) {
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

      for (size_t rowIdx = 0; rowIdx < filtered.size(); ++rowIdx) {
        const uint16_t zid = filtered[rowIdx].id;
        const bool headerMatched = filtered[rowIdx].headerMatched;
        const auto &clusters = store->getClustersForZone(zid);
        const size_t tileCount = store->getTileCount(zid);
        const auto color = Domain::TileZoneStoreBase::colorForId(zid);
        const bool isExpanded =
            !clusters.empty() &&
            (expandedZones_.contains(zid) || !needle.empty());

        ImGui::PushID(static_cast<int>(zid));
        const ImVec2 cMin = ImGui::GetCursorScreenPos();
        const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
        ImGui::InvisibleButton("##tfs_card", ImVec2(availW, cardH));
        const bool hovered = ImGui::IsItemHovered();
        const auto chev = paletteEntityCardChevronRect(cMin, cMax, 0.0f);

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          if (!clusters.empty() &&
              pointInRect(ImGui::GetIO().MousePos, chev.minPos, chev.maxPos)) {
            if (isExpanded) expandedZones_.erase(zid);
            else expandedZones_.insert(zid);
          } else {
            selectedClusterIndex_ = -1;
            selectZoneId(ctx, activeZoneId, zid, true);
          }
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            !clusters.empty() && ctx.onNavigateToPosition &&
            !pointInRect(ImGui::GetIO().MousePos, chev.minPos, chev.maxPos)) {
          ctx.onNavigateToPosition(largestClusterAnchor(clusters));
        }
        if (ImGui::BeginPopupContextItem("##tfs_ctx")) {
          if (ImGui::MenuItem("Select Zone Brush")) {
            selectedClusterIndex_ = -1;
            selectZoneId(ctx, activeZoneId, zid, true);
          }
          if (ImGui::MenuItem("Go to Largest Area", nullptr, false,
                              !clusters.empty() &&
                                  ctx.onNavigateToPosition != nullptr)) {
            ctx.onNavigateToPosition(largestClusterAnchor(clusters));
          }
          if (!clusters.empty() &&
              ImGui::MenuItem(isExpanded ? "Collapse Areas" : "Expand Areas")) {
            if (isExpanded) expandedZones_.erase(zid);
            else expandedZones_.insert(zid);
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
        const std::string rightMeta = std::format(
            "({} {})", tileCount, tileCount == 1 ? "tile" : "tiles");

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
            const auto &cl = clusters[k];
            if (!needle.empty() && !headerMatched &&
                !clusterMatchesFilter(cl, k, needle)) {
              continue;
            }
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
                const std::string text = std::format(
                    "[{}, {}, {}]", cl.anchor.x, cl.anchor.y, cl.anchor.z);
                ImGui::SetClipboardText(text.c_str());
              }
              ImGui::EndPopup();
            }

            const std::string aIdx = std::format("#{}", k + 1);
            const std::string aTitle = std::format("Area #{}", k + 1);
            const std::string aSub = std::format("[{}, {}, {}]", cl.anchor.x,
                                                 cl.anchor.y, cl.anchor.z);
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
        }
        ImGui::PopID();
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

  ImGui::BeginDisabled(!ctx.brushController || store == nullptr);
  if (ImGui::Button(ICON_FA_PAINTBRUSH " Paint", ImVec2(btnW, 0))) {
    const uint16_t paintId = (activeZoneId == 0) ? 1 : activeZoneId;
    selectZoneId(ctx, activeZoneId, paintId, true);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Paint the selected TFS zone ID");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!ctx.brushController || store == nullptr);
  if (ImGui::Button(ICON_FA_ERASER " Erase (0)", ImVec2(btnW, 0))) {
    selectZoneId(ctx, activeZoneId, 0, true);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Activate zone eraser (clears all zone IDs from painted tiles)");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_TRASH " Clear", ImVec2(btnW, 0))) {
    requestClearZone(ctx, activeZoneId);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Remove selected zone ID from all tiles");
  }
}

void TfsZonePanelView::renderModals(const ZonePanelContext &ctx,
                                    uint16_t &activeZoneId) {
  if (clearConfirm_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && pendingClearZoneId_ != 0) {
    const uint16_t delId = pendingClearZoneId_;
    pendingClearZoneId_ = 0;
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
        if (activeZoneId == delId) {
          selectedClusterIndex_ = -1;
        }
        if (ctx.history) ctx.history->endOperation(ctx.map);
        if (ctx.onMapModified) ctx.onMapModified();
      } else if (ctx.history) {
        ctx.history->cancelOperation();
      }
    }
  }
}

} // namespace MapEditor::UI
