#include "UI/Windows/Palettes/WaypointPaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Core/BrushId.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {
namespace {

bool isPlaced(const Domain::Position &pos) noexcept { return pos.x > 0 && pos.y > 0; }

} // namespace

const char *WaypointPaletteView::icon() const noexcept { return ICON_FA_FLAG; }

void WaypointPaletteView::onActivated(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) lastBrushController_ = ctx.brushController;
  if (ctx.modeCoordinator) lastModeCoordinator_ = ctx.modeCoordinator;
  if (!selectedName_.empty() && ctx.map) {
    if (const auto *wp = ctx.map->getWaypointByName(selectedName_)) {
      selectWaypoint(ctx, wp->name, true);
      return;
    }
  }
  if (ctx.brushController && ctx.brushController->hasBrush() &&
      ctx.modeCoordinator) {
    ctx.modeCoordinator->setBaseTool(Core::CanvasBaseTool::Select);
  }
}

void WaypointPaletteView::saveMapSessionState(Domain::MapBrushSessionState &out) const {
  if (!selectedName_.empty()) out.waypoint_name = selectedName_;
}

void WaypointPaletteView::restoreMapSessionState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  if (map && !state.waypoint_name.empty()) {
    if (const auto *wp = map->getWaypointByName(state.waypoint_name)) {
      selectedName_ = wp->name;
      return;
    }
  }
  selectedName_.clear();
}

void WaypointPaletteView::onMapSessionChanged() {
  if (nameModalOpen_) {
    pendingCloseNameModalTitle_ = nameModalIsRename_
                                      ? "Rename Waypoint###WpNameModal"
                                      : "Add Waypoint###WpNameModal";
  }
  selectedName_.clear();
  pendingDeleteName_.clear();
  renameSourceName_.clear();
  nameModalOpen_ = false;
  shouldOpenNameModal_ = false;
  deleteConfirm_.reset();
  if (lastBrushController_) {
    if (auto *wb = lastBrushController_->getWaypointBrush()) {
      wb->setWaypointName("");
      if (lastBrushController_->getSelectedBrush() == wb &&
          lastModeCoordinator_) {
        lastModeCoordinator_->forgetSelectedBrush();
      }
    }
  }
}

void WaypointPaletteView::onSessionUnbound() {
  onMapSessionChanged();
  lastBrushController_ = nullptr;
  lastModeCoordinator_ = nullptr;
}

void WaypointPaletteView::selectWaypoint(const HardcodedPaletteContext &ctx,
                                         const std::string &name,
                                         bool activateBrush) {
  selectedName_ = name;
  if (ctx.brushController) {
    if (auto *wb = ctx.brushController->getWaypointBrush()) {
      wb->setWaypointName(name);
    }
    if (activateBrush && !name.empty() && ctx.modeCoordinator) {
      ctx.modeCoordinator->activateBrush(
          ctx.brushController->getWaypointBrush(),
          Core::BrushActivationReason::UserPick);
    }
  }
}

void WaypointPaletteView::requestDeleteWaypoint(
    const HardcodedPaletteContext &ctx, const std::string &name) {
  if (!ctx.map) return;
  const auto *wp = ctx.map->getWaypointByName(name);
  if (!wp) return;
  pendingDeleteName_ = wp->name;
  std::string msg = std::format("Delete waypoint '{}'?", wp->name);
  if (isPlaced(wp->position)) {
    msg += std::format("\nPosition: [{}, {}, {}]", wp->position.x,
                       wp->position.y, wp->position.z);
  }
  deleteConfirm_.show("Delete Waypoint", msg, ICON_FA_TRASH " Delete", true);
}

void WaypointPaletteView::renderControls(
    const HardcodedPaletteContext & /*ctx*/, bool /*horizontal*/) {
  renderEntityListToolbar("##wp_tb", sortMode_, filterBuffer_.data(),
                          filterBuffer_.size());
}

void WaypointPaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                     bool /*horizontal*/) {
  if (ctx.brushController) lastBrushController_ = ctx.brushController;
  if (ctx.modeCoordinator) lastModeCoordinator_ = ctx.modeCoordinator;
  if (!ctx.map) {
    ImGui::TextDisabled(ICON_FA_FLAG " Load a map to view waypoints");
    return;
  }

  const std::string_view needle = MapEditor::Utils::trimAsciiWhitespace(filterBuffer_.data());
  std::vector<const Domain::ChunkedMap::Waypoint *> filtered;
  const auto &waypoints = ctx.map->getWaypoints();
  filtered.reserve(waypoints.size());
  for (const auto &wp : waypoints) {
    if (!needle.empty() &&
        !MapEditor::Utils::containsInsensitive(wp.name, needle)) {
      const std::string posStr =
          isPlaced(wp.position)
              ? std::format("{}, {}, {}", wp.position.x, wp.position.y, wp.position.z)
              : std::string("unplaced");
      if (!MapEditor::Utils::containsInsensitive(posStr, needle)) continue;
    }
    filtered.push_back(&wp);
  }
  if (sortMode_ != EntitySortMode::DefaultAsc) {
    std::sort(filtered.begin(), filtered.end(), [this](const auto *a, const auto *b) {
      const int cmp = MapEditor::Utils::compareIgnoreCaseAscii(a->name, b->name);
      if (cmp != 0) return (sortMode_ == EntitySortMode::AlphaDesc) ? (cmp > 0) : (cmp < 0);
      return a->name < b->name;
    });
  }

  const PaletteSlotColors colors = resolvePaletteSlotColors();
  const float cardH = paletteEntityCardHeight();

  if (ImGui::BeginChild("##WaypointList", ImVec2(0, 0),
                        ImGuiChildFlags_Borders)) {
    if (filtered.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_FLAG " No waypoints found");
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float availW = std::max(32.0f, ImGui::GetContentRegionAvail().x);
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(filtered.size()), cardH + 2.0f);
      while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          const auto *wp = filtered[static_cast<size_t>(i)];
          const bool placed = isPlaced(wp->position);
          ImGui::PushID(i);
          const ImVec2 cMin = ImGui::GetCursorScreenPos();
          const ImVec2 cMax(cMin.x + availW, cMin.y + cardH);
          ImGui::InvisibleButton("##wp_card", ImVec2(availW, cardH));
          const bool hovered = ImGui::IsItemHovered();
          if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            selectWaypoint(ctx, wp->name, true);
          }
          if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
              placed && ctx.onNavigateToPosition) {
            ctx.onNavigateToPosition(wp->position);
          }
          if (ImGui::BeginPopupContextItem("##wp_ctx")) {
            if (ImGui::MenuItem("Go To", nullptr, false,
                                placed && ctx.onNavigateToPosition != nullptr)) {
              ctx.onNavigateToPosition(wp->position);
            }
            if (ImGui::MenuItem("Select Waypoint Brush")) {
              selectWaypoint(ctx, wp->name, true);
            }
            if (ImGui::MenuItem("Copy Position", nullptr, false, placed)) {
              const std::string text = std::format(
                  "[{}, {}, {}]", wp->position.x, wp->position.y, wp->position.z);
              ImGui::SetClipboardText(text.c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Rename...")) {
              selectedName_ = wp->name;
              nameModalIsRename_ = true;
              renameSourceName_ = wp->name;
              MapEditor::Utils::copyTruncate(nameBuf_, wp->name);
              shouldOpenNameModal_ = true;
            }
            if (ImGui::MenuItem("Delete...")) {
              selectedName_ = wp->name;
              requestDeleteWaypoint(ctx, wp->name);
            }
            ImGui::EndPopup();
          }

          const std::string idxText = std::format("#{}", i + 1);
          const std::string subtitle =
              placed ? std::format("Position: [{}, {}, {}]", wp->position.x,
                                   wp->position.y, wp->position.z)
                     : std::string("Position: Unplaced");

          drawPaletteEntityCard(
              dl,
              PaletteEntityCardSpec{
                  .minPos = cMin,
                  .maxPos = cMax,
                  .indexText = idxText,
                  .indicator = Core::TileIndicatorType::Waypoint,
                  .title = wp->name,
                  .subtitle = subtitle,
                  .selected = (!selectedName_.empty() &&
                               MapEditor::Utils::equalsIgnoreCaseAscii(selectedName_, wp->name)),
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

float WaypointPaletteView::footerHeight(
    const HardcodedPaletteContext & /*ctx*/) const noexcept {
  const float h = (ImGui::GetCurrentContext() != nullptr)
                      ? ImGui::GetFrameHeight()
                      : 22.0f;
  const float sp = (ImGui::GetCurrentContext() != nullptr)
                       ? ImGui::GetStyle().ItemSpacing.y
                       : 4.0f;
  return h + sp + 2.0f;
}

void WaypointPaletteView::openAddWaypointModal() noexcept {
  nameModalIsRename_ = false;
  renameSourceName_.clear();
  nameBuf_[0] = '\0';
  shouldOpenNameModal_ = true;
}

void WaypointPaletteView::renderFooter(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) {
    lastBrushController_ = ctx.brushController;
  }
  if (ctx.modeCoordinator) {
    lastModeCoordinator_ = ctx.modeCoordinator;
  }
  const bool hasMap = (ctx.map != nullptr);
  const bool hasSel =
      hasMap && !selectedName_.empty() &&
      ctx.map->getWaypointByName(selectedName_) != nullptr;
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  const float btnW =
      std::max(40.0f, (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f);

  ImGui::Separator();

  ImGui::BeginDisabled(!hasMap);
  if (ImGui::Button(ICON_FA_CIRCLE_PLUS " Add", ImVec2(btnW, 0))) {
    openAddWaypointModal();
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Add a new waypoint (unplaced until painted on map)");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasSel);
  if (ImGui::Button(ICON_FA_PEN " Rename", ImVec2(btnW, 0))) {
    nameModalIsRename_ = true;
    renameSourceName_ = selectedName_;
    MapEditor::Utils::copyTruncate(nameBuf_, selectedName_);
    shouldOpenNameModal_ = true;
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Rename selected waypoint");
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(!hasSel);
  if (ImGui::Button(ICON_FA_CIRCLE_MINUS " Remove", ImVec2(btnW, 0))) {
    requestDeleteWaypoint(ctx, selectedName_);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Delete selected waypoint");
  }
}

void WaypointPaletteView::renderNameModal(const HardcodedPaletteContext &ctx) {
  const char *popupId = nameModalIsRename_ ? "Rename Waypoint###WpNameModal"
                                           : "Add Waypoint###WpNameModal";
  if (shouldOpenNameModal_) pendingCloseNameModalTitle_.clear();
  Utils::drainPendingPopupModalClose(pendingCloseNameModalTitle_);
  if (shouldOpenNameModal_) {
    ImGui::OpenPopup(popupId);
    shouldOpenNameModal_ = false;
    nameModalOpen_ = true;
  }
  if (!nameModalOpen_) return;

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(popupId, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    ImGui::TextUnformatted("Waypoint name:");
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputText("##wp_name_input", nameBuf_.data(), nameBuf_.size());

    const std::string trimmed(MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data()));
    bool duplicate = false;
    if (ctx.map && !trimmed.empty()) {
      if (const auto *existing = ctx.map->getWaypointByName(trimmed)) {
        if (!nameModalIsRename_ || existing->name != renameSourceName_) {
          duplicate =
              (MapEditor::Utils::equalsIgnoreCaseAscii(existing->name, trimmed) &&
               (!nameModalIsRename_ ||
                !MapEditor::Utils::equalsIgnoreCaseAscii(existing->name,
                                                         renameSourceName_)));
        }
      }
    }
    const bool valid = (ctx.map != nullptr) && !trimmed.empty() && !duplicate;
    if (duplicate) {
      ImGui::TextColored(SemanticColors::DangerText(),
                         ICON_FA_TRIANGLE_EXCLAMATION
                         " Waypoint name already exists.");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const char *okLbl = nameModalIsRename_ ? ICON_FA_CHECK " Rename"
                                           : ICON_FA_PLUS " Create";
    const char *cancelLbl = ICON_FA_XMARK " Cancel";
    const ImGuiStyle &style = ImGui::GetStyle();
    const float btnW = std::max(
        92.0f, std::max(ImGui::CalcTextSize(okLbl).x,
                        ImGui::CalcTextSize(cancelLbl).x) +
                   style.FramePadding.x * 2.0f + 16.0f);
    const float totalW = btnW * 2.0f + style.ItemSpacing.x;
    ImGui::SetCursorPosX(
        ImGui::GetCursorPosX() +
        std::max(0.0f, ImGui::GetContentRegionAvail().x - totalW));

    const ImVec4 accent = SemanticColors::INFO;
    ImGui::BeginDisabled(!valid);
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
    const bool pressedOk = ImGui::Button(okLbl, ImVec2(btnW, 0));
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();

    const bool pressedEnter =
        valid && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
         ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
    if (pressedOk || pressedEnter) {
      if (nameModalIsRename_) {
        if (trimmed != renameSourceName_) {
          if (ctx.history) {
            ctx.history->beginOperation("Rename waypoint",
                                        Domain::History::ActionType::Properties);
            ctx.history->recordWaypointBefore(ctx.map, renameSourceName_);
            ctx.history->recordWaypointBefore(ctx.map, trimmed);
          }
          if (ctx.map->renameWaypoint(renameSourceName_, trimmed)) {
            if (ctx.history) ctx.history->endOperation(ctx.map);
            selectedName_ = trimmed;
            if (ctx.brushController) {
              if (auto *wb = ctx.brushController->getWaypointBrush();
                  wb && MapEditor::Utils::equalsIgnoreCaseAscii(
                            wb->getWaypointName(), renameSourceName_)) {
                wb->setWaypointName(trimmed);
              }
            }
            if (ctx.onMapModified) ctx.onMapModified();
          } else if (ctx.history) {
            ctx.history->cancelOperation();
          }
        }
      } else {
        if (ctx.history) {
          ctx.history->beginOperation("Add waypoint",
                                      Domain::History::ActionType::Properties);
          ctx.history->recordWaypointBefore(ctx.map, trimmed);
        }
        if (ctx.map->upsertWaypoint(trimmed, Domain::Position{0, 0, 0})) {
          if (ctx.history) ctx.history->endOperation(ctx.map);
          selectWaypoint(ctx, trimmed, true);
          if (ctx.onMapModified) ctx.onMapModified();
        } else if (ctx.history) {
          ctx.history->cancelOperation();
        }
      }
      ImGui::CloseCurrentPopup();
      nameModalOpen_ = false;
    }

    ImGui::SameLine();
    if (ImGui::Button(cancelLbl, ImVec2(btnW, 0)) ||
        (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         ImGui::IsKeyPressed(ImGuiKey_Escape))) {
      ImGui::CloseCurrentPopup();
      nameModalOpen_ = false;
    }
    ImGui::EndPopup();
  } else {
    nameModalOpen_ = false;
  }
}

void WaypointPaletteView::renderModals(const HardcodedPaletteContext &ctx) {
  if (ctx.brushController) lastBrushController_ = ctx.brushController;
  if (ctx.modeCoordinator) lastModeCoordinator_ = ctx.modeCoordinator;
  renderNameModal(ctx);

  if (deleteConfirm_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && !pendingDeleteName_.empty()) {
    const std::string delName = pendingDeleteName_;
    pendingDeleteName_.clear();
    const auto *wp = ctx.map->getWaypointByName(delName);
    const Domain::Position wpPos = wp ? wp->position : Domain::Position{};
    if (ctx.history) {
      ctx.history->beginOperation("Delete waypoint",
                                  Domain::History::ActionType::Delete);
      ctx.history->recordWaypointBefore(ctx.map, delName);
      if (isPlaced(wpPos)) ctx.history->recordTileBefore(wpPos, ctx.map->getTile(wpPos));
    }
    if (isPlaced(wpPos)) {
      if (auto *tile = ctx.map->getTile(wpPos)) tile->setWaypointBrushId(Core::InvalidBrushId);
    }
    ctx.map->removeWaypointByName(delName);
    if (ctx.history) ctx.history->endOperation(ctx.map);
    if (MapEditor::Utils::equalsIgnoreCaseAscii(selectedName_, delName)) {
      selectedName_.clear();
    }
    if (ctx.brushController) {
      if (auto *wb = ctx.brushController->getWaypointBrush();
          wb && MapEditor::Utils::equalsIgnoreCaseAscii(wb->getWaypointName(),
                                                        delName)) {
        wb->setWaypointName("");
        if (ctx.brushController->getSelectedBrush() == wb &&
            ctx.modeCoordinator) {
          ctx.modeCoordinator->forgetSelectedBrush();
        }
      }
    }
    if (ctx.onMapModified) ctx.onMapModified();
  }
}

} // namespace MapEditor::UI
