#include "CanaryZonePanelView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Panels/Zones/ZoneClusterHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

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
  expandedZones_.clear();
  selectedZoneId_ = 0;
  selectedClusterIndex_ = -1;
  deletedActiveZoneId_ = 0;
  shouldOpenNameModal_ = false;
  nameModalOpen_ = false;
  name_modal_escape_guard_.reset();
  feedbackOwner_.cancelPending();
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

void CanaryZonePanelView::renderControls(const ZonePanelContext & /*ctx*/,
                                         uint16_t & /*activeZoneId*/) {
  const auto tb = renderEntityListToolbar(
      "##canary_zone_tb", sortMode_, filterBuffer_.data(), filterBuffer_.size(),
      EntityListToolbarConfig{.showExpandCollapse = true});
  if (tb.expandAllClicked) {
    expandAllPending_ = true;
  }
  if (tb.collapseAllClicked) {
    collapseAllPending_ = true;
  }
}

void CanaryZonePanelView::renderClusterRow(
    const ZonePanelContext &ctx, uint16_t &activeZoneId, uint16_t zid,
    const std::string &name, const Domain::CachedZoneCluster &cl, size_t k,
    const Domain::ZoneColor &color, ImDrawList *dl, float availW, float cardH,
    const PaletteSlotColors &colors) {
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

void CanaryZonePanelView::renderZoneRow(
    const ZonePanelContext &ctx, uint16_t &activeZoneId, uint16_t zid,
    const std::string &name, bool headerMatched,
    const std::vector<Domain::CachedZoneCluster> &clusters, size_t tileCount,
    std::string_view needle, ImDrawList *dl, float availW, float cardH,
    const PaletteSlotColors &colors) {
  const auto color = Domain::TileZoneStoreBase::colorForId(zid);
  const bool isExpanded =
      !clusters.empty() && (expandedZones_.contains(zid) || !needle.empty());

  ImGui::PushID(static_cast<int>(zid));
  const ImVec2 cMin = ImGui::GetCursorScreenPos();
  const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
  ImGui::InvisibleButton("##zone_card", ImVec2(availW, cardH));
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
      selectZone(ctx, activeZoneId, zid, name, true);
    }
  }
  if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      !clusters.empty() && ctx.onNavigateToPosition &&
      !ZoneClusterHelpers::pointInRect(ImGui::GetIO().MousePos, chev.minPos,
                                       chev.maxPos)) {
    ctx.onNavigateToPosition(ZoneClusterHelpers::largestClusterAnchor(clusters));
  }
  if (ImGui::BeginPopupContextItem("##zone_ctx")) {
    if (ImGui::MenuItem("Select Zone Brush")) {
      selectedClusterIndex_ = -1;
      selectZone(ctx, activeZoneId, zid, name, true);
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
    if (ImGui::MenuItem("Rename...")) {
      selectedClusterIndex_ = -1;
      selectZone(ctx, activeZoneId, zid, name, false);
      nameModalIsRename_ = true;
      renameZoneId_ = zid;
      MapEditor::Utils::copyTruncate(nameBuf_, name);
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
      if (!needle.empty() && !headerMatched &&
          !ZoneClusterHelpers::clusterMatchesFilter(clusters[k], k, needle)) {
        continue;
      }
      renderClusterRow(ctx, activeZoneId, zid, name, clusters[k], k, color, dl,
                       availW, cardH, colors);
    }
  }
  ImGui::PopID();
}

void CanaryZonePanelView::renderBody(const ZonePanelContext &ctx,
                                     uint16_t &activeZoneId) {
  if (deletedActiveZoneId_ != 0 && activeZoneId == deletedActiveZoneId_) {
    activeZoneId = 0;
    deletedActiveZoneId_ = 0;
  }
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
  const std::string_view needle = MapEditor::Utils::trimAsciiWhitespace(filterBuffer_.data());
  std::vector<FilteredZone> filtered;
  filtered.reserve(store->getZones().size());
  for (const auto &[zid, name] : store->getZones()) {
    bool headerMatched = true;
    if (!needle.empty()) {
      const std::string idStr = std::to_string(zid);
      headerMatched = MapEditor::Utils::containsInsensitive(name, needle) ||
                      idStr.find(needle) != std::string::npos;
      if (!headerMatched && !ZoneClusterHelpers::anyClusterMatchesFilter(
                                store->getClustersForZone(zid), needle)) {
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
              const int cmp = MapEditor::Utils::compareIgnoreCaseAscii(a.name, b.name);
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
      for (const auto &entry : filtered) {
        renderZoneRow(ctx, activeZoneId, entry.id, entry.name,
                      entry.headerMatched, store->getClustersForZone(entry.id),
                      store->getTileCount(entry.id), needle, dl, availW, cardH,
                      colors);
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

void CanaryZonePanelView::openAddZoneModal() noexcept {
  nameModalIsRename_ = false;
  renameZoneId_ = 0;
  nameBuf_[0] = '\0';
  shouldOpenNameModal_ = true;
}

void CanaryZonePanelView::renderFooter(const ZonePanelContext &ctx,
                                       uint16_t &activeZoneId) {
  if (deletedActiveZoneId_ != 0 && activeZoneId == deletedActiveZoneId_) {
    activeZoneId = 0;
    deletedActiveZoneId_ = 0;
  }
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
    openAddZoneModal();
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      store != nullptr ? "Create a new named zone"
                       : "Canary zone store is not active on this map",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_PEN " Rename", ImVec2(btnW, 0))) {
    nameModalIsRename_ = true;
    renameZoneId_ = activeZoneId;
    const std::string cur = store->getZoneName(activeZoneId);
    MapEditor::Utils::copyTruncate(nameBuf_, cur);
    shouldOpenNameModal_ = true;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      hasZone ? "Rename selected zone"
              : (store != nullptr ? "Select a zone to rename"
                                  : "Canary zone store is not active on this map"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasZone);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(btnW, 0))) {
    requestDeleteZone(ctx, activeZoneId);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      hasZone ? "Delete selected zone and clear its tiles"
              : (store != nullptr ? "Select a zone to remove"
                                  : "Canary zone store is not active on this map"),
      ImGuiHoveredFlags_AllowWhenDisabled);
}

void CanaryZonePanelView::requestDeleteZone(const ZonePanelContext &ctx,
                                            uint16_t zoneId) {
  if (!ctx.map || !ctx.feedbackSink) {
    return;
  }
  const auto *store = ctx.map->getCanaryZoneStore();
  if (!store) {
    return;
  }
  const std::string name = store->getZoneName(zoneId);
  if (name.empty()) {
    return;
  }
  feedbackOwner_.cancelPending();
  const size_t tileCount = store->getTileCount(zoneId);
  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedbackSink,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = Core::UserFeedback::Severity::Warning,
          .title = "Delete Zone",
          .message = std::format(
              "Delete zone '{}' (#{})?\nThis will clear {} painted tile(s).",
              name, zoneId, tileCount),
          .source = "CanaryZones",
          .owner_token = feedbackOwner_.token(),
          .confirm_label = "Delete",
          .confirm_icon = ICON_FA_TRASH,
          .confirm_emphasis =
              Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, ctx, zoneId]() { executeDeleteZone(ctx, zoneId); },
          .cancel_icon = ICON_FA_XMARK,
      });
}

void CanaryZonePanelView::executeDeleteZone(const ZonePanelContext &ctx,
                                            uint16_t delId) {
  if (!ctx.map || delId == 0) {
    return;
  }
  auto *store = ctx.map->getCanaryZoneStore();
  if (!store) {
    return;
  }
  if (ctx.history) {
    ctx.history->beginOperation("Delete Canary zone",
                                Domain::History::ActionType::Delete);
    ctx.history->recordZoneMetadataBefore(ctx.map);
    const auto &posSet = store->getPositionsForZone(delId);
    std::vector<Domain::Position> affected(posSet.begin(), posSet.end());
    ctx.history->recordZonePositionsBefore(ctx.map, affected);
  }
  if (store->removeZone(delId)) {
    ctx.map->markChanged();
    expandedZones_.erase(delId);
    deletedActiveZoneId_ = delId;
    if (selectedZoneId_ == delId) {
      selectedZoneId_ = 0;
      selectedClusterIndex_ = -1;
      if (ctx.onActiveZoneChanged) ctx.onActiveZoneChanged(0);
    }
    if (ctx.brushController) {
      if (auto *zb = ctx.brushController->getZoneBrush();
          zb && zb->getZoneId() == delId) {
        zb->setZoneId(0, {});
        if (ctx.brushController->getSelectedBrush() == zb) {
          if (ctx.modeCoordinator) {
            ctx.modeCoordinator->forgetSelectedBrush();
          }
        } else {
          ctx.brushController->refreshPreviewProvider();
        }
      }
    }
    if (ctx.history) ctx.history->endOperation(ctx.map);
    if (ctx.onMapModified) ctx.onMapModified();
  } else if (ctx.history) {
    ctx.history->cancelOperation();
  }
}

void CanaryZonePanelView::renderNameModal(const ZonePanelContext &ctx,
                                          uint16_t &activeZoneId) {
  const char *popupId = nameModalIsRename_ ? "Rename Zone###CanaryZoneModal"
                                           : "Add Zone###CanaryZoneModal";
  const bool justOpened = shouldOpenNameModal_;
  if (shouldOpenNameModal_) {
    shouldOpenNameModal_ = false;
    nameModalOpen_ = true;
    name_modal_escape_guard_.reset();
  }
  if (!nameModalOpen_) {
    return;
  }

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), justOpened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  if (ImGui::Begin(popupId, nullptr, kFlags)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      auto *store = ctx.map ? ctx.map->getCanaryZoneStore() : nullptr;
      ImGui::TextUnformatted("Zone name:");
      ImGui::SetNextItemWidth(260.0f * dpi);
      if (justOpened || ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
      }
      ImGui::InputText("##canary_zone_name", nameBuf_.data(), nameBuf_.size());

      const std::string trimmed(MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data()));
      const bool reservedDefault =
          MapEditor::Utils::equalsIgnoreCaseAscii(trimmed, "default");
      uint16_t conflictId =
          (store && !trimmed.empty()) ? store->findZoneIdByName(trimmed) : 0;
      const bool duplicate =
          conflictId != 0 && (!nameModalIsRename_ || conflictId != renameZoneId_);
      const bool valid =
          store != nullptr && !trimmed.empty() && !reservedDefault && !duplicate;
      if (reservedDefault) {
        ImGui::TextColored(
            SemanticColors::DangerText(),
            ICON_FA_TRIANGLE_EXCLAMATION
            " 'default' is a reserved Canary zone name and cannot be used.");
      } else if (duplicate) {
        ImGui::TextColored(SemanticColors::DangerText(),
                           ICON_FA_TRIANGLE_EXCLAMATION
                           " Zone name already exists.");
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      const char *okLbl = nameModalIsRename_ ? ICON_FA_CHECK " Rename"
                                             : ICON_FA_PLUS " Create";
      const char *cancelLbl = ICON_FA_XMARK " Cancel";
      const float btnW = Utils::computeClusterButtonWidth({okLbl, cancelLbl});
      const ImVec2 btnSize(btnW, ImGui::GetFrameHeight());
      Utils::alignRightCluster(2u, btnW);

      const bool pressedOk = Utils::renderAccentButton(
          okLbl, SemanticColors::INFO, btnSize, !valid);
      const char *okTip =
          valid
              ? (nameModalIsRename_ ? "Rename zone (Enter)"
                                    : "Create zone (Enter)")
              : (reservedDefault
                     ? "'default' is reserved by Canary and cannot be used as a zone name"
                     : (duplicate ? "A zone with this name already exists"
                                  : (store == nullptr
                                         ? "Canary zone store is not active on this map"
                                         : "Enter a zone name")));
      Utils::SetTooltipOnHover(okTip, ImGuiHoveredFlags_AllowWhenDisabled);

      const bool pressedEnter =
          valid && !justOpened && !ImGui::IsWindowAppearing() &&
          !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
      if (pressedOk || pressedEnter) {
        if (ctx.history) {
          ctx.history->beginOperation(nameModalIsRename_ ? "Rename Canary zone"
                                                         : "Create Canary zone",
                                      Domain::History::ActionType::Properties);
          ctx.history->recordZoneMetadataBefore(ctx.map);
        }
        if (nameModalIsRename_) {
          if (store->renameZone(renameZoneId_, trimmed)) {
            ctx.map->markChanged();
            if (ctx.history) ctx.history->endOperation(ctx.map);
            selectZone(ctx, activeZoneId, renameZoneId_, trimmed, false);
            if (ctx.onMapModified) ctx.onMapModified();
          } else if (ctx.history) {
            ctx.history->cancelOperation();
          }
        } else {
          const uint16_t createdId = store->createZone(trimmed);
          if (createdId != 0) {
            ctx.map->markChanged();
            if (ctx.history) ctx.history->endOperation(ctx.map);
            selectZone(ctx, activeZoneId, createdId, trimmed, true);
            if (ctx.onMapModified) ctx.onMapModified();
          } else if (ctx.history) {
            ctx.history->cancelOperation();
          }
        }
        nameModalOpen_ = false;
        name_modal_escape_guard_.reset();
      }

      ImGui::SameLine();
      const bool escCancel = name_modal_escape_guard_.consumeEscapeIfSafe();
      if (Utils::renderSubtleDismissButton(cancelLbl, btnSize) || escCancel) {
        nameModalOpen_ = false;
        name_modal_escape_guard_.reset();
      }
      Utils::SetTooltipOnHover("Cancel (Esc)");
    }
  }
  ImGui::End();
}

void CanaryZonePanelView::renderModals(const ZonePanelContext &ctx,
                                       uint16_t &activeZoneId) {
  if (deletedActiveZoneId_ != 0 && activeZoneId == deletedActiveZoneId_) {
    activeZoneId = 0;
    deletedActiveZoneId_ = 0;
  }
  if (ctx.map) {
    renderNameModal(ctx, activeZoneId);
  }
}

} // namespace MapEditor::UI
