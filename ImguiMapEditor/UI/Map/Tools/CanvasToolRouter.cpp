#include "CanvasToolRouter.h"

#include "Application/EditorSession.h"
#include "Brushes/BrushController.h"
#include "IconsFontAwesome6.h"

namespace MapEditor::UI::Tools {

ActiveCanvasToolState resolveActiveToolState(const ToolResolveInput &input) {
  ActiveCanvasToolState state;
  state.isPanning = input.isPanning;
  state.isLassoActive = input.isLassoActive;
  state.isItemDragging = input.isItemDragging;
  state.isBoxSelecting = input.isBoxSelecting;

  if (input.brushController) {
    state.baseTool = input.brushController->getActiveTool();
  } else {
    state.baseTool = Core::CanvasBaseTool::Select;
  }

  // Priority stack: Paste > TownTemplePick > MagicWand (spring-loaded) > BaseTool
  if (input.session && input.session->isPasting()) {
    state.activeOverride = Core::CanvasToolOverride::Paste;
  } else if (input.brushController &&
             input.brushController->getCurrentBrush() &&
             input.brushController->getCurrentBrush()->getType() ==
                 Brushes::BrushType::TownTemple) {
    state.activeOverride = Core::CanvasToolOverride::TownTemplePick;
  } else if (input.isHovered && !input.wantTextInput && !input.appFocusLost &&
             input.tabDown && !input.hasActiveInteraction) {
    state.activeOverride = Core::CanvasToolOverride::MagicWand;
  } else {
    state.activeOverride = Core::CanvasToolOverride::None;
  }

  return state;
}

std::optional<Core::CanvasCursorSpec>
resolveCursorSpec(const ActiveCanvasToolState &state,
                  const Brushes::BrushController *brushController,
                  bool isHovered, bool isBrushStrokeActive) {
  if (!isHovered && !state.isPanning && !state.isLassoActive &&
      !state.isItemDragging && !state.isBoxSelecting && !isBrushStrokeActive) {
    return std::nullopt;
  }

  if (state.isPanning) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Hand};
  }
  if (state.isLassoActive) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Lasso,
                                  .iconGlyph = ICON_FA_DRAW_POLYGON};
  }
  if (state.isPasteActive()) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair,
                                  .iconGlyph = ICON_FA_PASTE};
  }
  if (state.isMagicWandActive()) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair,
                                  .iconGlyph = ICON_FA_WAND_MAGIC_SPARKLES};
  }
  if (state.activeOverride == Core::CanvasToolOverride::TownTemplePick) {
    return Core::CanvasCursorSpec{
        .kind = Core::CanvasCursorKind::Crosshair,
        .iconGlyph = ICON_FA_LOCATION_DOT,
        .badgeText = "Click map to set temple position | Esc: Cancel",
        .badgeAccentArgb = 0xFFFFC864u};
  }
  if (state.isItemDragging) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Move};
  }

  if (brushController) {
    if (auto spec = brushController->getActiveCursorSpec()) {
      switch (spec->kind) {
      case Core::CanvasCursorKind::Bucket:
        spec->iconGlyph = ICON_FA_FILL_DRIP;
        break;
      case Core::CanvasCursorKind::NotAllowed:
        spec->iconGlyph = ICON_FA_BAN;
        break;
      case Core::CanvasCursorKind::Move:
        spec->iconGlyph = ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT;
        break;
      default:
        break;
      }
      return spec;
    }
  }

  return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Arrow};
}

} // namespace MapEditor::UI::Tools
