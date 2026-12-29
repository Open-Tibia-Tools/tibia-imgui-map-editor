#pragma once

namespace MapEditor {
namespace Brushes {
class BrushController;
}
namespace Services {
class BrushSettingsService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
}
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI::Panels {

/**
 * Renders the collapsible "Experimental" autoborder section (Z-order override,
 * Smart-Auto edge feathering, and Raw-Shape border art) inside
 * BrushSettingsPanel.
 */
class BrushExperimentalSectionView {
public:
  void render(Services::BrushSettingsService &service,
              Brushes::BrushController &controller) const;

private:
  struct ModeSelectorCapabilities {
    bool groundOnly = false;
    bool canFeather = false;
    bool canBorderArt = false;
    bool anyActive = false;
  };

  [[nodiscard]] bool
  renderZOrderRow(Services::Autoborder::AutoborderExperimentalConfig &cfg,
                  bool anyActive) const;
  [[nodiscard]] bool renderModeSelectorRow(
      Services::Autoborder::AutoborderExperimentalConfig &cfg,
      const ModeSelectorCapabilities &caps) const;
  [[nodiscard]] bool renderFeatheringControls(
      Services::Autoborder::AutoborderExperimentalConfig &cfg,
      Brushes::BrushController &controller) const;
  [[nodiscard]] bool renderBorderArtControls(
      Services::Autoborder::AutoborderExperimentalConfig &cfg,
      Brushes::BrushController &controller) const;
};

} // namespace MapEditor::UI::Panels
