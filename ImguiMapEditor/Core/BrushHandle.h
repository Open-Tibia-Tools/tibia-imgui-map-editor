#pragma once

namespace MapEditor::Brushes {
class IBrush;
}

namespace MapEditor::Core {

/**
 * Non-owning opaque brush pointer vocabulary alias so Domain models
 * (e.g. TilesetEntry) never forward-declare or depend on the Brushes layer.
 */
using BrushPtr = Brushes::IBrush *;
using ConstBrushPtr = const Brushes::IBrush *;

} // namespace MapEditor::Core
