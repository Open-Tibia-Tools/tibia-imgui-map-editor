#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Core {

enum class SlotStyle : uint8_t {
  Sunken = 0,
  Rounded = 1,
};

[[nodiscard]] constexpr std::string_view
slotStyleToString(SlotStyle style) noexcept {
  switch (style) {
  case SlotStyle::Sunken:
    return "sunken";
  case SlotStyle::Rounded:
    return "rounded";
  }
  return "rounded";
}

[[nodiscard]] constexpr SlotStyle
slotStyleFromString(std::string_view str) noexcept {
  if (str == "sunken") {
    return SlotStyle::Sunken;
  }
  if (str == "rounded") {
    return SlotStyle::Rounded;
  }
  return SlotStyle::Rounded;
}

} // namespace MapEditor::Core
