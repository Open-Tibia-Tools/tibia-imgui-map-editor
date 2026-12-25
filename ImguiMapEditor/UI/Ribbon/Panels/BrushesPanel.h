#pragma once

#include "../Interfaces/IRibbonPanel.h"

namespace MapEditor {

namespace Core {
class ICanvasModeService;
}

namespace Brushes {
class BrushController;
}

namespace Services {
class HotkeyRegistry;
}

namespace UI {
class PaletteWindowManager;
namespace Ribbon {

/**
 * Brushes panel for the ribbon.
 * Controls active tool and built-in brush selection.
 */
class BrushesPanel : public IRibbonPanel {
public:
  explicit BrushesPanel(Brushes::BrushController *controller,
                        PaletteWindowManager *paletteManager = nullptr,
                        const Services::HotkeyRegistry *hotkeys = nullptr,
                        Core::ICanvasModeService *modeCoordinator = nullptr);
  ~BrushesPanel() override = default;

  const char *GetPanelName() const override { return "Brushes"; }
  const char *GetPanelID() const override { return "Brushes###RibbonBrushes"; }
  void Render() override;

private:
  void renderToolButtons();
  void renderBrushButtons();

  Brushes::BrushController *controller_;
  PaletteWindowManager *palette_manager_ = nullptr;
  const Services::HotkeyRegistry *hotkeys_ = nullptr;
  Core::ICanvasModeService *mode_coordinator_ = nullptr;
};

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
