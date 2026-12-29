#pragma once

namespace MapEditor {
namespace Brushes {
class BrushController;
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
 * Renders the "Size" section (shape toggles, legacy preset buttons, and
 * exact/aspect-locked X/Y sliders) inside BrushSettingsPanel.
 */
class BrushSizeSectionView {
public:
  void render(Services::BrushSettingsService &service,
              const Brushes::BrushController &controller,
              const UI::IconTextureCache *iconCache) const;

private:
  void renderShapeAndPresetButtons(Services::BrushSettingsService &service,
                                   const UI::IconTextureCache *iconCache,
                                   float btnSize) const;
  void renderAxisSliders(Services::BrushSettingsService &service,
                         float btnSize) const;
};

} // namespace MapEditor::UI::Panels
