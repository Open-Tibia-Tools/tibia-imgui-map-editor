#pragma once

#include <cstdint>
#include <string>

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
  std::string badgeText;
  uint32_t badgeAccentArgb = 0xFF82E1FFu;
};

} // namespace MapEditor::Core
