#pragma once

#include "UI/Panels/BrushSettings/BrushExperimentalSectionView.h"
#include "UI/Panels/BrushSettings/BrushMainToolsSectionView.h"
#include "UI/Panels/BrushSettings/BrushOtherSectionView.h"
#include "UI/Panels/BrushSettings/BrushSizeSectionView.h"

namespace MapEditor {
namespace Core {
class ICanvasModeService;
}
namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes
namespace Services {
class BrushSettingsService;
}
namespace UI {
class IconTextureCache;
}
} // namespace MapEditor

namespace MapEditor::UI::Panels {

/**
 * Dockable RME-style Brush Settings / Tool Options panel coordinating
 * dedicated section views:
 * - Main tools (icon grids)
 * - Size (X/Y exact and aspect ratio locked sliders)
 * - Other (family-specific checkboxes and sliders)
 * - Experimental (optional autoborder overrides)
 */
class BrushSettingsPanel {
public:
  explicit BrushSettingsPanel(Services::BrushSettingsService *brushService,
                              Brushes::BrushController *brushController,
                              Brushes::BrushRegistry *brushRegistry,
                              UI::IconTextureCache *iconCache);
  ~BrushSettingsPanel() = default;

  // Non-copyable
  BrushSettingsPanel(const BrushSettingsPanel &) = delete;
  BrushSettingsPanel &operator=(const BrushSettingsPanel &) = delete;

  void setModeCoordinator(Core::ICanvasModeService *coordinator) noexcept {
    modeCoordinator_ = coordinator;
  }

  void render(bool *p_visible = nullptr, bool registries_busy = false);

private:
  Services::BrushSettingsService *service_;
  Brushes::BrushController *controller_;
  Brushes::BrushRegistry *registry_;
  UI::IconTextureCache *iconCache_;
  Core::ICanvasModeService *modeCoordinator_ = nullptr;

  BrushMainToolsSectionView mainToolsSection_;
  BrushSizeSectionView sizeSection_;
  BrushOtherSectionView otherSection_;
  BrushExperimentalSectionView experimentalSection_;
};

} // namespace MapEditor::UI::Panels
