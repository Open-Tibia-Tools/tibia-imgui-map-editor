#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor {

enum class UiAnimationMode : uint8_t {
  Off = 0,
  OnHover = 1,
  Always = 2,
};

[[nodiscard]] inline const char *
uiAnimationModeToString(UiAnimationMode mode) noexcept {
  switch (mode) {
  case UiAnimationMode::Off:
    return "off";
  case UiAnimationMode::OnHover:
    return "on_hover";
  case UiAnimationMode::Always:
    return "always";
  }
  return "on_hover";
}

[[nodiscard]] inline UiAnimationMode
uiAnimationModeFromString(std::string_view str) noexcept {
  if (str == "off") {
    return UiAnimationMode::Off;
  }
  if (str == "always") {
    return UiAnimationMode::Always;
  }
  return UiAnimationMode::OnHover;
}

} // namespace MapEditor
