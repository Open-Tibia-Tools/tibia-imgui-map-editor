#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Core {

enum class CanvasBaseTool : uint8_t {
  Select,
  Paint,
  Bucket,
};

enum class CanvasToolOverride : uint8_t {
  None,
  MagicWand,
  Paste,
  TownTemplePick,
};

enum class BrushActivationReason : uint8_t {
  UserPick,        // Palette, Ribbon, BrushSettings, BrowseTile Select RAW
  ContextMenuPick, // MapContextMenu "Select * Brush" / "Select Groundbrush -> ..."
  Eyedropper,      // Ctrl+Alt+Click smart brush pick on canvas
  TownTemplePick,  // EditTownDialog / TownPalette temple placement override
};

enum class RightClickTransition : uint8_t {
  CancelledOverride,
  OpenMenuPreservingBrush,
  OpenMenuInSelectMode,
};

struct CanvasFrameInput {
  bool isHovered = false;
  bool wantTextInput = false;
  bool appFocusLost = false;
  bool magicWandInputActive = false;
  bool hasActiveGesture = false;
  bool isPanning = false;
  bool isLassoActive = false;
  bool isItemDragging = false;
  bool isBoxSelecting = false;
};

struct ActiveCanvasToolState {
  CanvasBaseTool baseTool = CanvasBaseTool::Select;
  CanvasToolOverride activeOverride = CanvasToolOverride::None;
  bool isPanning = false;
  bool isLassoActive = false;
  bool isItemDragging = false;
  bool isBoxSelecting = false;

  [[nodiscard]] bool isMagicWandActive() const noexcept {
    return activeOverride == CanvasToolOverride::MagicWand;
  }
  [[nodiscard]] bool isPasteActive() const noexcept {
    return activeOverride == CanvasToolOverride::Paste;
  }
  [[nodiscard]] bool isBucketActive() const noexcept {
    return activeOverride == CanvasToolOverride::None &&
           baseTool == CanvasBaseTool::Bucket;
  }
};

enum class CanvasCursorKind : uint8_t {
  Arrow,
  Crosshair,
  Bucket,
  NotAllowed,
  Hand,
  Move,
  Lasso,
};

struct CanvasCursorSpec {
  CanvasCursorKind kind = CanvasCursorKind::Arrow;
  const char *iconGlyph = nullptr;
  std::string_view badgeText;
  uint32_t badgeAccentArgb = 0xFF82E1FFu;
};

} // namespace MapEditor::Core
