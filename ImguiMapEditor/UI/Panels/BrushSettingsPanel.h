#pragma once

#include <string>

namespace MapEditor {
namespace Core {
class ICanvasModeService;
}
namespace Brushes {
class BrushController;
class BrushRegistry;
class IBrush;
}
namespace Services {
class BrushSettingsService;
}
namespace UI {
class IconTextureCache;
}
} // namespace MapEditor

namespace MapEditor::UI::Panels {

/**
 * Dockable RME-style Brush Settings / Tool Options panel.
 * Replaces the old BrushSizePanel with a final 1:1 RME layout:
 * - Main tools (icon grids)
 * - Size (X/Y exact and aspect ratio locked sliders)
 * - Other (family-specific checkboxes and sliders)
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

  // Render the panel interface
  void render(bool *p_visible = nullptr);

private:
  Services::BrushSettingsService *service_;
  Brushes::BrushController *controller_;
  Brushes::BrushRegistry *registry_;
  UI::IconTextureCache *iconCache_;
  Core::ICanvasModeService *modeCoordinator_ = nullptr;

  std::string lastCreatureBrushName_;
  bool lastCreatureBrushIsNpc_ = false;

  void renderMainTools();
  void renderCreatureToolButtons(const Brushes::IBrush *activeBrush,
                                 float buttonSize);
  void renderStandardToolGrid(float buttonSize);
  void renderSize();
  void renderOther();
  void renderExperimental();

  void selectCreatureTool();
};

} // namespace MapEditor::UI::Panels
