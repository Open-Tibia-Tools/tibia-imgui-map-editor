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
} // namespace Brushes
namespace UI {
class IconTextureCache;
}
} // namespace MapEditor

namespace MapEditor::UI::Panels {

/**
 * Renders the "Main tools" icon grid in BrushSettingsPanel and remembers the
 * last selected creature brush for quick toggling between creature and spawn
 * tools.
 */
class BrushMainToolsSectionView {
public:
  struct Context {
    Brushes::BrushController *controller = nullptr;
    Brushes::BrushRegistry *registry = nullptr;
    UI::IconTextureCache *iconCache = nullptr;
    Core::ICanvasModeService *modeCoordinator = nullptr;
  };

  void render(const Context &ctx);

private:
  void renderCreatureToolButtons(const Context &ctx,
                                 const Brushes::IBrush *activeBrush,
                                 float buttonSize);
  void renderStandardToolGrid(const Context &ctx, float buttonSize) const;
  void selectCreatureTool(const Context &ctx);

  std::string lastCreatureBrushName_;
  bool lastCreatureBrushIsNpc_ = false;
};

} // namespace MapEditor::UI::Panels
