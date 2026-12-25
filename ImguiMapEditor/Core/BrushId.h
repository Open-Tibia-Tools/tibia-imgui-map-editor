#pragma once

#include <cstdint>

namespace MapEditor::Core {

using BrushId = uint32_t;
inline constexpr BrushId InvalidBrushId = 0;

} // namespace MapEditor::Core

namespace MapEditor::Brushes {

using Core::BrushId;
using Core::InvalidBrushId;

} // namespace MapEditor::Brushes
