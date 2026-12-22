#include "CanaryZonePanelView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "UI/Core/Theme.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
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

std::string_view CanaryZonePanelView::systemId() const noexcept {
  return Domain::ZoneSystems::kCanary;
}

std::string_view CanaryZonePanelView::displayName() const noexcept {
  return "Canary Zones";
}

std::unique_ptr<IZonePanelView> CanaryZonePanelView::clone() const {
  return std::make_unique<CanaryZonePanelView>();
}

void CanaryZonePanelView::onSessionUnbound() {
  if (nameModalOpen_) {
    pendingCloseNameModalTitle_ = nameModalIsRename_
                                      ? "Rename Zone###CanaryZoneModal"
                                      : "Add Zone###CanaryZoneModal";
  }
  expandedZones_.clear();
  selectedZoneId_ = 0;
  selectedClusterIndex_ = -1;
  pendingDeleteZoneId_ = 0;
  shouldOpenNameModal_ = false;
  nameModalOpen_ = false;
  deleteConfirm_.reset();
}

void CanaryZonePanelView::selectZone(const ZonePanelContext &ctx,
                                     uint16_t &activeZoneId, uint16_t zoneId,
                                     const std::string &name,
                                     bool activateBrush) {
  activeZoneId = zoneId;
  selectedZoneId_ = zoneId;
  if (ctx.brushController) {
    if (auto *zb = ctx.brushController->getZoneBrush()) {
      zb->setZoneId(zoneId, name);
      if (activateBrush && zoneId != 0) {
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

void CanaryZonePanelView::renderControls(const ZonePanelContext & /*ctx*/,
                                         uint16_t & /*activeZoneId*/) {
  const auto tb = renderEntityListToolbar(
      "##canary_zone_tb", sortMode_, filterBuffer_, sizeof(filterBuffer_),
      EntityListToolbarConfig{.showExpandCollapse = true});
  if (tb.expandAllClicked) {
    expandAllPending_ = true;
  }
  if (tb.collapseAllClicked) {
    collapseAllPending_ = true;
  }
}

void CanaryZonePanelView::renderBody(const ZonePanelContext &ctx,
                                     uint16_t &activeZoneId) {
  auto *store = ctx.map ? ctx.map->getCanaryZoneStore() : nullptr;
  if (!store) {
    ImGui::TextDisabled("Canary zone store is not active on this map.");
    return;
  }

  struct FilteredZone {
    uint16_t id = 0;
    std::string name;
    bool headerMatched = true;
  };
  const std::string_view needle = trimAsciiWhitespace(filterBuffer_);
  std::vector<FilteredZone> filtered;
  filtered.reserve(store->getZones().size());
  for (const auto &[zid, name] : store->getZones()) {
    bool headerMatched = true;
    if (!needle.empty()) {
      const std::string idStr = std::to_string(zid);
      headerMatched = containsInsensitive(name, needle) ||
                      idStr.find(needle) != std::string::npos;
      if (!headerMatched &&
          !anyClusterMatchesFilter(store->getClustersForZone(zid), needle)) {
        continue;
      }
    }
    filtered.push_back(FilteredZone{zid, name, headerMatched});
  }
  std::sort(filtered.begin(), filtered.end(),
            [this](const FilteredZone &a, const FilteredZone &b) {
              if (sortMode_ == EntitySortMode::DefaultAsc) {
                return a.id < b.id;
              }
              const int cmp = compareInsensitive(a.name, b.name);
              if (cmp != 0) {
                return (sortMode_ == EntitySortMode::AlphaAsc) ? (cmp < 0)
                                                               : (cmp > 0);
              }
              return a.id < b.id;
            });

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

  if (ImGui::BeginChild("##CanaryZoneList", ImVec2(0, 0),
                        ImGuiChildFlags_Borders)) {
    if (filtered.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_VECTOR_SQUARE " No zones found");
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float availW = std::max(32.0f, ImGui::GetContentRegionAvail().x);

      for (size_t rowIdx = 0; rowIdx < filtered.size(); ++rowIdx) {
        const uint16_t zid = filtered[rowIdx].id;
        const std::string &name = filtered[rowIdx].name;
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
        ImGui::InvisibleButton("##zone_card", ImVec2(availW, cardH));
        const bool hovered = ImGui::IsItemHovered();
        const auto chev = paletteEntityCardChevronRect(cMin, cMax, 0.0f);

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          if (!clusters.empty() &&
              pointInRect(ImGui::GetIO().MousePos, chev.minPos, chev.maxPos)) {
            if (isExpanded) {
              expandedZones_.erase(zid);
            } else {
              expandedZones_.insert(zid);
            }
          } else {
            selectedClusterIndex_ = -1;
            selectZone(ctx, activeZoneId, zid, name, true);
          }
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            !clusters.empty() && ctx.onNavigateToPosition &&
            !pointInRect(ImGui::GetIO().MousePos, chev.minPos, chev.maxPos)) {
          ctx.onNavigateToPosition(largestClusterAnchor(clusters));
        }
        if (ImGui::BeginPopupContextItem("##zone_ctx")) {
          if (ImGui::MenuItem("Select Zone Brush")) {
            selectedClusterIndex_ = -1;
            selectZone(ctx, activeZoneId, zid, name, true);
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
          if (ImGui::MenuItem("Rename...")) {
            selectedClusterIndex_ = -1;
            selectZone(ctx, activeZoneId, zid, name, false);
            nameModalIsRename_ = true;
            renameZoneId_ = zid;
            std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", name.c_str());
            shouldOpenNameModal_ = true;
          }
          if (ImGui::MenuItem("Delete Zone...")) {
            selectedClusterIndex_ = -1;
            selectZone(ctx, activeZoneId, zid, name, false);
            requestDeleteZone(ctx, zid);
          }
          ImGui::EndPopup();
        }

        const std::string idxText = std::format("#{}", zid);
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
                .title = name,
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
            ImGui::InvisibleButton("##area_card", ImVec2(availW, cardH));
            const bool aHov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
              selectedClusterIndex_ = static_cast<int>(k);
              selectZone(ctx, activeZoneId, zid, name, true);
            }
            if (aHov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
                ctx.onNavigateToPosition) {
              ctx.onNavigateToPosition(cl.anchor);
            }
            if (ImGui::BeginPopupContextItem("##area_ctx")) {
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

float CanaryZonePanelView::footerHeight() const noexcept {
  const float h = (ImGui::GetCurrentContext() != nullptr)
                      ? ImGui::GetFrameHeight()
                      : 22.0f;
  const float sp = (ImGui::GetCurrentContext() != nullptr)
                       ? ImGui::GetStyle().ItemSpacing.y
                       : 4.0f;
  return h + sp + 2.0f;
}

void CanaryZonePanelView::renderFooter(const ZonePanelContext &ctx,
                                       uint16_t &activeZoneId) {
  auto *store = ctx.map ? ctx.map->getCanaryZoneStore() : nullptr;
  const bool hasZone =
      store != nullptr && activeZoneId != 0 &&
      !store->getZoneName(activeZoneId).empty();
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float btnW =
      std::max(40.0f, (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f);

  ImGui::Separator();

  ImGui::BeginDisabled(store == nullptr);
  if (ImGui::Button(ICON_FA_CIRCLE_PLUS " Add", ImVec2(btnW, 0))) {
    nameModalIsRename_ = false;
    renameZoneId_ = 0;
    nameBuf_[0] = '\0';
    shouldOpenNameModal_ = true;
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Create a new named zone");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_PEN " Rename", ImVec2(btnW, 0))) {
    nameModalIsRename_ = true;
    renameZoneId_ = activeZoneId;
    const std::string cur = store->getZoneName(activeZoneId);
    std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", cur.c_str());
    shouldOpenNameModal_ = true;
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Rename selected zone");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(btnW, 0))) {
    requestDeleteZone(ctx, activeZoneId);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Delete selected zone and clear its tiles");
  }
}

} // namespace MapEditor::UI
