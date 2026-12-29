#pragma once

namespace MapEditor {
namespace Brushes {
class BrushController;
class IBrush;
} // namespace Brushes
namespace Services {
class BrushSettingsService;
}
} // namespace MapEditor

namespace MapEditor::UI::Panels {

/**
 * Renders the "Other" brush-family-specific options section (thickness, spawn
 * parameters, auto-border, structure protection, floor-below, and door flags)
 * inside BrushSettingsPanel.
 */
class BrushOtherSectionView {
public:
  void render(Services::BrushSettingsService &service,
              Brushes::BrushController &controller) const;

private:
  struct Visibility {
    bool thickness = false;
    bool randomizeDoodads = false;
    bool rawLikeSimone = false;
    bool spawn = false;
    bool previewBorder = false;
    bool autoBorder = false;
    bool lockDoors = false;
    bool drawBelow = false;
    bool structureProtection = false;
    bool borderInvert = false;
    bool borderGroundMerge = false;

    [[nodiscard]] bool any() const noexcept;
    [[nodiscard]] bool hasNumericInputs() const noexcept;
    [[nodiscard]] bool hasCheckboxes() const noexcept;
  };

  [[nodiscard]] static Visibility
  resolveVisibility(const Brushes::IBrush *activeBrush);

  void renderTopCheckboxes(Services::BrushSettingsService &service,
                           const Visibility &vis) const;
  void renderBorderOptions(Services::BrushSettingsService &service,
                           const Brushes::IBrush *activeBrush,
                           const Visibility &vis) const;
  void renderBottomCheckboxes(Services::BrushSettingsService &service,
                              const Visibility &vis) const;
};

} // namespace MapEditor::UI::Panels
