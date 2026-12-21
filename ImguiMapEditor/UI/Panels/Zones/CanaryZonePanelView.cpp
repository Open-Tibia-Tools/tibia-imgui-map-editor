#include "CanaryZonePanelView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <vector>

namespace MapEditor::UI {

std::string_view CanaryZonePanelView::systemId() const noexcept {
  return Domain::ZoneSystems::kCanary;
}

std::string_view CanaryZonePanelView::displayName() const noexcept {
  return "Canary Zones";
}

ZonePanelRenderResult
CanaryZonePanelView::render(Domain::ChunkedMap &map,
                            Domain::History::HistoryManager *history,
                            uint16_t active_zone_id) {
  ZonePanelRenderResult result{false, active_zone_id};
  auto *store = map.getCanaryZoneStore();
  if (!store) {
    ImGui::TextDisabled("Canary zone store is not active on this map.");
    return result;
  }

  ImGui::SetNextItemWidth(-ImGui::GetFrameHeightWithSpacing());
  ImGui::InputTextWithHint("##new_canary_zone", "New zone name...",
                           &new_zone_name_);
  ImGui::SameLine();
  const float btn = ImGui::GetFrameHeight();
  const bool can_add =
      !new_zone_name_.empty() && store->findZoneIdByName(new_zone_name_) == 0;
  ImGui::BeginDisabled(!can_add);
  if (ImGui::Button(ICON_FA_PLUS "##add_canary_zone", ImVec2(btn, btn))) {
    if (history) {
      history->beginOperation("Create Canary zone",
                              Domain::History::ActionType::Properties);
      history->recordZoneMetadataBefore(&map);
    }
    const uint16_t created_id = store->createZone(new_zone_name_);
    if (created_id != 0) {
      map.markChanged();
      result.active_zone_id = created_id;
      result.selection_changed = true;
      new_zone_name_.clear();
      if (history) {
        history->endOperation(&map);
      }
    } else if (history) {
      history->cancelOperation();
    }
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Create zone");
  }

  ImGui::Separator();

  std::vector<std::pair<uint16_t, std::string>> sorted(store->getZones().begin(),
                                                       store->getZones().end());
  std::sort(sorted.begin(), sorted.end(),
            [](const auto &a, const auto &b) { return a.first < b.first; });

  for (const auto &[zid, name] : sorted) {
    ImGui::PushID(static_cast<int>(zid));
    const size_t count = store->getTileCount(zid);
    const bool selected = (result.active_zone_id == zid);

    if (renaming_id_ == zid) {
      ImGui::SetNextItemWidth(-btn * 2.0f - 8.0f);
      ImGui::InputText("##rename_zone", &rename_buffer_);
      ImGui::SameLine();
      if (ImGui::Button(ICON_FA_CHECK "##ok", ImVec2(btn, btn))) {
        if (history) {
          history->beginOperation("Rename Canary zone",
                                  Domain::History::ActionType::Properties);
          history->recordZoneMetadataBefore(&map);
        }
        if (store->renameZone(zid, rename_buffer_)) {
          map.markChanged();
          if (history) history->endOperation(&map);
        } else if (history) {
          history->cancelOperation();
        }
        renaming_id_ = 0;
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save zone name");
      ImGui::SameLine();
      if (ImGui::Button(ICON_FA_XMARK "##cancel", ImVec2(btn, btn))) {
        renaming_id_ = 0;
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cancel rename");
    } else {
      const std::string label =
          std::to_string(zid) + " - " + name + " (" + std::to_string(count) + ")";
      if (ImGui::Selectable(label.c_str(), selected, 0,
                            ImVec2(ImGui::GetContentRegionAvail().x - btn * 2.0f - 8.0f, 0))) {
        result.active_zone_id = zid;
        result.selection_changed = true;
      }
      ImGui::SameLine();
      if (ImGui::Button(ICON_FA_PEN "##ren", ImVec2(btn, btn))) {
        renaming_id_ = zid;
        rename_buffer_ = name;
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rename zone");
      ImGui::SameLine();
      if (ImGui::Button(ICON_FA_TRASH "##del", ImVec2(btn, btn))) {
        if (history) {
          history->beginOperation("Delete Canary zone",
                                  Domain::History::ActionType::Properties);
          history->recordZoneMetadataBefore(&map);
          const auto &pos_set = store->getPositionsForZone(zid);
          std::vector<Domain::Position> affected(pos_set.begin(), pos_set.end());
          history->recordZonePositionsBefore(&map, affected);
        }
        if (store->removeZone(zid)) {
          map.markChanged();
          if (result.active_zone_id == zid) {
            result.active_zone_id = 0;
            result.selection_changed = true;
          }
          if (history) history->endOperation(&map);
        } else if (history) {
          history->cancelOperation();
        }
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete zone");
    }
    ImGui::PopID();
  }

  return result;
}

} // namespace MapEditor::UI
