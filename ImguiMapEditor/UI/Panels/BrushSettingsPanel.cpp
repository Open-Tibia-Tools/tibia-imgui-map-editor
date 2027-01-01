#include "UI/Panels/BrushSettingsPanel.h"

#include "Brushes/BrushController.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include <imgui.h>

namespace MapEditor::UI::Panels {

BrushSettingsPanel::BrushSettingsPanel(
    Services::BrushSettingsService *brushService,
    Brushes::BrushController *brushController,
    Brushes::BrushRegistry *brushRegistry, UI::IconTextureCache *iconCache)
    : service_(brushService), controller_(brushController),
      registry_(brushRegistry), iconCache_(iconCache) {}

void BrushSettingsPanel::render(bool *p_visible, bool registries_busy) {
  if (p_visible && !*p_visible) {
    return;
  }

  // Stable ImGui ID is BrushSettings, displayed title is "Brush settings"
  if (ImGui::Begin("Brush settings###BrushSettings", p_visible)) {
    if (!registries_busy && controller_ && service_) {
      const BrushMainToolsSectionView::Context mainToolsCtx{
          .controller = controller_,
          .registry = registry_,
          .iconCache = iconCache_,
          .modeCoordinator = modeCoordinator_,
      };
      mainToolsSection_.render(mainToolsCtx);

      const auto *activeBrush = controller_->getCurrentBrush();
      if (BrushToolOptionsModel::hasBrushSizeControls(activeBrush)) {
        ImGui::Separator();
        sizeSection_.render(*service_, *controller_, iconCache_);
      }

      ImGui::Separator();
      otherSection_.render(*service_, *controller_);

      if (BrushToolOptionsModel::hasExperimentalAutoborderControls(activeBrush)) {
        ImGui::Separator();
        experimentalSection_.render(*service_, *controller_);
      }
    }
  }
  ImGui::End();
}

} // namespace MapEditor::UI::Panels
