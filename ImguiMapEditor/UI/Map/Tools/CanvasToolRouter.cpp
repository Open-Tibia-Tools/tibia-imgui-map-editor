#include "CanvasToolRouter.h"

#include "Brushes/BrushController.h"
#include "IconsFontAwesome6.h"
#include <string_view>

namespace MapEditor::UI::Tools {

namespace {
constexpr std::string_view kTownTemplePickBadge =
    "Click map to set temple position | Esc: Cancel";
} // namespace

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
        .badgeText = kTownTemplePickBadge,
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
