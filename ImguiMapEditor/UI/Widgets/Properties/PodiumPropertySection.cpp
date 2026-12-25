#include "PodiumPropertySection.h"

#include "PropertyWidgets.h"
#include "Services/Map/EntityPropertyService.h"
#include <imgui.h>

namespace MapEditor::UI::Properties {

bool renderPodiumControls(Services::Map::PodiumPropertyEdit &podium,
                          bool warn_otbm5_omitted) {
  bool changed = false;

  if (warn_otbm5_omitted) {
    ImGui::TextDisabled(
        "Note: Podium outfit is omitted when saving as OTBM v5.");
    ImGui::Spacing();
  }

  changed |= PropertyWidgets::inputDirection(podium.direction);
  changed |= ImGui::Checkbox("Show Outfit", &podium.show_outfit);
  ImGui::SameLine();
  changed |= ImGui::Checkbox("Show Mount", &podium.show_mount);
  changed |= ImGui::Checkbox("Show Platform", &podium.show_platform);

  if (podium.show_outfit || podium.show_mount) {
    ImGui::Separator();
    changed |= PropertyWidgets::inputOutfit(podium);
  }

  return changed;
}

} // namespace MapEditor::UI::Properties
