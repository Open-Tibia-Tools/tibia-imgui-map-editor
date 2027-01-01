#pragma once

#include "Core/KeyCodes.h"
#include <magic_enum/magic_enum.hpp>

template <>
struct magic_enum::customize::enum_range<MapEditor::Core::KeyCode> {
  static constexpr int min = 0;
  static constexpr int max = 360;
};
