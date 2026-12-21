#pragma once
#include "../Interfaces/IRibbonPanel.h"

namespace MapEditor {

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
 * Controls active brush selection.
 */
class BrushesPanel : public IRibbonPanel {
public:
  explicit BrushesPanel(Brushes::BrushController *controller,
                        PaletteWindowManager *paletteManager = nullptr,
                        const Services::HotkeyRegistry *hotkeys = nullptr);
  ~BrushesPanel() override = default;

  // IRibbonPanel interface
  const char *GetPanelName() const override { return "Brushes"; }
  const char *GetPanelID() const override { return "Brushes###RibbonBrushes"; }
  void Render() override;

private:
  Brushes::BrushController *controller_;
  PaletteWindowManager *palette_manager_ = nullptr;
  const Services::HotkeyRegistry *hotkeys_ = nullptr;
  int selected_brush_ = 0;
};

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
