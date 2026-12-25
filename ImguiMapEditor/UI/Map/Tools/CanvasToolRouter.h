#pragma once

#include "Core/CanvasToolTypes.h"
#include <optional>

namespace MapEditor::Brushes {
class BrushController;
}

namespace MapEditor::UI::Tools {

using Core::ActiveCanvasToolState;

[[nodiscard]] std::optional<Core::CanvasCursorSpec>
resolveCursorSpec(const ActiveCanvasToolState &state,
                  const Brushes::BrushController *brushController,
                  bool isHovered, bool isBrushStrokeActive);

} // namespace MapEditor::UI::Tools
