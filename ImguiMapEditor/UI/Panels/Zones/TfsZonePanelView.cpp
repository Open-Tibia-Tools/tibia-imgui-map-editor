#include "TfsZonePanelView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include <algorithm>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {

std::string_view TfsZonePanelView::systemId() const noexcept {
  return Domain::ZoneSystems::kTfs;
}

std::string_view TfsZonePanelView::displayName() const noexcept {
  return "TFS Zones";
}

ZonePanelRenderResult
TfsZonePanelView::render(Domain::ChunkedMap &map,
                         Domain::History::HistoryManager * /*history*/,
                         uint16_t active_zone_id) {
  ZonePanelRenderResult result{false, active_zone_id};
  auto *store = map.getTfsZoneStore();
  if (!store) {
    ImGui::TextDisabled("TFS zone store is not active on this map.");
    return result;
  }

  int id_val = static_cast<int>(active_zone_id);
  ImGui::TextUnformatted("Zone ID (0 = clear all)");
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::InputInt("##tfs_zone_id", &id_val)) {
    id_val = std::clamp(id_val, 0, 65535);
    if (static_cast<uint16_t>(id_val) != active_zone_id) {
      result.active_zone_id = static_cast<uint16_t>(id_val);
      result.selection_changed = true;
    }
  }

  ImGui::Separator();
  ImGui::TextUnformatted("Used Zone IDs");
  const auto used = store->getUsedZoneIds();
  if (used.empty()) {
    ImGui::TextDisabled("No tiles assigned yet.");
    return result;
  }

  for (uint16_t zid : used) {
    ImGui::PushID(static_cast<int>(zid));
    const size_t count = store->getTileCount(zid);
    const std::string label =
        "Zone " + std::to_string(zid) + " (" + std::to_string(count) + " tiles)";
    if (ImGui::Selectable(label.c_str(), result.active_zone_id == zid)) {
      result.active_zone_id = zid;
      result.selection_changed = true;
    }
    ImGui::PopID();
  }
  return result;
}

} // namespace MapEditor::UI
