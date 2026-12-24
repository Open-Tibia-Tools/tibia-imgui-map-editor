#pragma once

#include "Core/CanvasToolTypes.h"
#include <optional>

namespace MapEditor::AppLogic {
class EditorSession;
}

namespace MapEditor::Brushes {
class BrushController;
}

namespace MapEditor::UI::Tools {

struct ActiveCanvasToolState {
  Core::CanvasBaseTool baseTool = Core::CanvasBaseTool::Select;
  Core::CanvasToolOverride activeOverride = Core::CanvasToolOverride::None;
  bool isPanning = false;
  bool isLassoActive = false;
  bool isItemDragging = false;
  bool isBoxSelecting = false;

  [[nodiscard]] bool isMagicWandActive() const noexcept {
    return activeOverride == Core::CanvasToolOverride::MagicWand;
  }
  [[nodiscard]] bool isPasteActive() const noexcept {
    return activeOverride == Core::CanvasToolOverride::Paste;
  }
  [[nodiscard]] bool isBucketActive() const noexcept {
    return activeOverride == Core::CanvasToolOverride::None &&
           baseTool == Core::CanvasBaseTool::Bucket;
  }
};

struct ToolResolveInput {
  const AppLogic::EditorSession *session = nullptr;
  const Brushes::BrushController *brushController = nullptr;
  bool isHovered = false;
  bool wantTextInput = false;
  bool appFocusLost = false;
  bool tabDown = false;
  bool hasActiveInteraction = false;
  bool isPanning = false;
  bool isLassoActive = false;
  bool isItemDragging = false;
  bool isBoxSelecting = false;
};

[[nodiscard]] ActiveCanvasToolState
resolveActiveToolState(const ToolResolveInput &input);

[[nodiscard]] std::optional<Core::CanvasCursorSpec>
resolveCursorSpec(const ActiveCanvasToolState &state,
                  const Brushes::BrushController *brushController,
                  bool isHovered, bool isBrushStrokeActive);

} // namespace MapEditor::UI::Tools
