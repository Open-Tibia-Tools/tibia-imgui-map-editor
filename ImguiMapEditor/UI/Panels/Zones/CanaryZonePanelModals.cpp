#include "CanaryZonePanelView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>
#include <vector>

namespace MapEditor::UI {

void CanaryZonePanelView::requestDeleteZone(const ZonePanelContext &ctx,
                                            uint16_t zoneId) {
  if (!ctx.map) {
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
  pendingDeleteZoneId_ = zoneId;
  const size_t tileCount = store->getTileCount(zoneId);
  const std::string msg = std::format(
      "Delete zone '{}' (#{})?\nThis will clear {} painted tile(s).", name,
      zoneId, tileCount);
  deleteConfirm_.show("Delete Zone", msg, ICON_FA_TRASH " Delete", true);
}

void CanaryZonePanelView::renderNameModal(const ZonePanelContext &ctx,
                                          uint16_t &activeZoneId) {
  const char *popupId = nameModalIsRename_ ? "Rename Zone###CanaryZoneModal"
                                           : "Add Zone###CanaryZoneModal";
  if (shouldOpenNameModal_) {
    ImGui::OpenPopup(popupId);
    shouldOpenNameModal_ = false;
    nameModalOpen_ = true;
  }
  if (!nameModalOpen_) {
    return;
  }

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(popupId, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      auto *store = ctx.map ? ctx.map->getCanaryZoneStore() : nullptr;
      ImGui::TextUnformatted("Zone name:");
      ImGui::SetNextItemWidth(260.0f);
      if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
      }
      ImGui::InputText("##canary_zone_name", nameBuf_, sizeof(nameBuf_));

      const std::string trimmed(MapEditor::Utils::trimAsciiWhitespace(nameBuf_));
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
      const ImGuiStyle &style = ImGui::GetStyle();
      const float btnW = std::max(
          92.0f, std::max(ImGui::CalcTextSize(okLbl).x,
                          ImGui::CalcTextSize(cancelLbl).x) +
                     style.FramePadding.x * 2.0f + 16.0f);
      const ImVec2 btnSize(btnW, ImGui::GetFrameHeight());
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
      const bool pressedOk = ImGui::Button(okLbl, btnSize);
      ImGui::PopStyleColor(4);
      ImGui::EndDisabled();
      if (!valid) {
        const char *disTip =
            reservedDefault
                ? "'default' is reserved by Canary and cannot be used as a zone name"
                : (duplicate ? "A zone with this name already exists"
                             : "Enter a zone name");
        Utils::SetTooltipOnHover(disTip, ImGuiHoveredFlags_AllowWhenDisabled);
      }

      const bool pressedEnter =
          valid && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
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
        ImGui::CloseCurrentPopup();
        nameModalOpen_ = false;
      }

      ImGui::SameLine();
      if (ImGui::Button(cancelLbl, btnSize) ||
          (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        ImGui::CloseCurrentPopup();
        nameModalOpen_ = false;
      }
    }
    ImGui::EndPopup();
  } else {
    nameModalOpen_ = false;
  }
}

void CanaryZonePanelView::renderModals(const ZonePanelContext &ctx,
                                       uint16_t &activeZoneId) {
  if (shouldOpenNameModal_) {
    pendingCloseNameModalTitle_.clear();
  }
  Utils::drainPendingPopupModalClose(pendingCloseNameModalTitle_);
  if (ctx.map) {
    renderNameModal(ctx, activeZoneId);
  }

  if (deleteConfirm_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && pendingDeleteZoneId_ != 0) {
    const uint16_t delId = pendingDeleteZoneId_;
    pendingDeleteZoneId_ = 0;
    if (auto *store = ctx.map->getCanaryZoneStore()) {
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
        if (activeZoneId == delId) {
          activeZoneId = 0;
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
  }
}

} // namespace MapEditor::UI
