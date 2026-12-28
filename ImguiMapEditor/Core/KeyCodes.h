#pragma once

#include <cstdint>
#include <magic_enum/magic_enum.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::Core {

/**
 * Platform-agnostic keyboard key codes used across Core, Domain, IO, Services,
 * Controllers, and UI. Numeric values match standard ASCII / GLFW key codes so
 * legacy platform bridges can cast directly without translation tables.
 */
enum class KeyCode : int32_t {
  None = 0,

  // Printable ASCII keys
  Space = 32,
  Apostrophe = 39,
  Comma = 44,
  Minus = 45,
  Period = 46,
  Slash = 47,
  Num0 = 48,
  Num1 = 49,
  Num2 = 50,
  Num3 = 51,
  Num4 = 52,
  Num5 = 53,
  Num6 = 54,
  Num7 = 55,
  Num8 = 56,
  Num9 = 57,
  Semicolon = 59,
  Equal = 61,
  A = 65,
  B = 66,
  C = 67,
  D = 68,
  E = 69,
  F = 70,
  G = 71,
  H = 72,
  I = 73,
  J = 74,
  K = 75,
  L = 76,
  M = 77,
  N = 78,
  O = 79,
  P = 80,
  Q = 81,
  R = 82,
  S = 83,
  T = 84,
  U = 85,
  V = 86,
  W = 87,
  X = 88,
  Y = 89,
  Z = 90,
  LeftBracket = 91,
  Backslash = 92,
  RightBracket = 93,
  GraveAccent = 96,

  // Navigation & editing keys
  Escape = 256,
  Enter = 257,
  Tab = 258,
  Backspace = 259,
  Insert = 260,
  Delete = 261,
  Right = 262,
  Left = 263,
  Down = 264,
  Up = 265,
  PageUp = 266,
  PageDown = 267,
  Home = 268,
  End = 269,

  // Lock & system keys
  CapsLock = 280,
  ScrollLock = 281,
  NumLock = 282,
  PrintScreen = 283,
  Pause = 284,

  // Function keys F1-F25
  F1 = 290,
  F2 = 291,
  F3 = 292,
  F4 = 293,
  F5 = 294,
  F6 = 295,
  F7 = 296,
  F8 = 297,
  F9 = 298,
  F10 = 299,
  F11 = 300,
  F12 = 301,
  F13 = 302,
  F14 = 303,
  F15 = 304,
  F16 = 305,
  F17 = 306,
  F18 = 307,
  F19 = 308,
  F20 = 309,
  F21 = 310,
  F22 = 311,
  F23 = 312,
  F24 = 313,
  F25 = 314,

  // Keypad keys
  KP0 = 320,
  KP1 = 321,
  KP2 = 322,
  KP3 = 323,
  KP4 = 324,
  KP5 = 325,
  KP6 = 326,
  KP7 = 327,
  KP8 = 328,
  KP9 = 329,
  KPDecimal = 330,
  KPDivide = 331,
  KPMultiply = 332,
  KPSubtract = 333,
  KPAdd = 334,
  KPEnter = 335,
  KPEqual = 336,

  // Modifier & menu keys
  LeftShift = 340,
  LeftControl = 341,
  LeftAlt = 342,
  LeftSuper = 343,
  RightShift = 344,
  RightControl = 345,
  RightAlt = 346,
  RightSuper = 347,
  Menu = 348
};

enum class MouseButton : int32_t {
  Left = 0,
  Right = 1,
  Middle = 2,
  Button4 = 3,
  Button5 = 4,
  Button6 = 5,
  Button7 = 6,
  Button8 = 7
};

enum class KeyMod : uint32_t {
  None = 0,
  Shift = 1u << 0,
  Control = 1u << 1,
  Alt = 1u << 2,
  Super = 1u << 3,
  CapsLock = 1u << 4,
  NumLock = 1u << 5
};

[[nodiscard]] constexpr uint32_t toMask(KeyMod mods) noexcept {
  return static_cast<uint32_t>(mods);
}

[[nodiscard]] constexpr KeyMod modFromMask(uint32_t mask) noexcept {
  return static_cast<KeyMod>(mask);
}

[[nodiscard]] constexpr KeyMod operator|(KeyMod lhs, KeyMod rhs) noexcept {
  return modFromMask(toMask(lhs) | toMask(rhs));
}

[[nodiscard]] constexpr KeyMod operator&(KeyMod lhs, KeyMod rhs) noexcept {
  return modFromMask(toMask(lhs) & toMask(rhs));
}

[[nodiscard]] constexpr KeyMod operator^(KeyMod lhs, KeyMod rhs) noexcept {
  return modFromMask(toMask(lhs) ^ toMask(rhs));
}

[[nodiscard]] constexpr KeyMod operator~(KeyMod mods) noexcept {
  return modFromMask(~toMask(mods));
}

constexpr KeyMod &operator|=(KeyMod &lhs, KeyMod rhs) noexcept {
  lhs = lhs | rhs;
  return lhs;
}

constexpr KeyMod &operator&=(KeyMod &lhs, KeyMod rhs) noexcept {
  lhs = lhs & rhs;
  return lhs;
}

constexpr KeyMod &operator^=(KeyMod &lhs, KeyMod rhs) noexcept {
  lhs = lhs ^ rhs;
  return lhs;
}

[[nodiscard]] constexpr bool hasMod(KeyMod mods, KeyMod flag) noexcept {
  return toMask(mods & flag) == toMask(flag) && toMask(flag) != 0;
}

[[nodiscard]] constexpr bool hasMod(uint32_t mask, KeyMod flag) noexcept {
  return (mask & toMask(flag)) == toMask(flag) && toMask(flag) != 0;
}

[[nodiscard]] constexpr bool hasMod(int mask, KeyMod flag) noexcept {
  return (static_cast<uint32_t>(mask) & toMask(flag)) == toMask(flag) &&
         toMask(flag) != 0;
}

[[nodiscard]] constexpr bool hasAnyMod(KeyMod mods, KeyMod mask) noexcept {
  return toMask(mods & mask) != 0;
}

inline constexpr KeyMod kPrimaryMods =
    KeyMod::Shift | KeyMod::Control | KeyMod::Alt | KeyMod::Super;

[[nodiscard]] constexpr bool isModifierKey(KeyCode key) noexcept {
  switch (key) {
  case KeyCode::LeftShift:
  case KeyCode::LeftControl:
  case KeyCode::LeftAlt:
  case KeyCode::LeftSuper:
  case KeyCode::RightShift:
  case KeyCode::RightControl:
  case KeyCode::RightAlt:
  case KeyCode::RightSuper:
    return true;
  default:
    return false;
  }
}

[[nodiscard]] constexpr KeyCode keyCodeFromDigitOffset(int32_t offset) noexcept {
  return static_cast<KeyCode>(static_cast<int32_t>(KeyCode::Num0) + offset);
}

} // namespace MapEditor::Core

template <>
struct magic_enum::customize::enum_range<MapEditor::Core::KeyCode> {
  static constexpr int min = 0;
  static constexpr int max = 360;
};

namespace MapEditor::Core {

[[nodiscard]] inline std::string toTomlKeyName(KeyCode key) {
  if (key >= KeyCode::Num0 && key <= KeyCode::Num9) {
    const auto digit = static_cast<char>(
        '0' + (static_cast<int32_t>(key) - static_cast<int32_t>(KeyCode::Num0)));
    return std::string(1, digit);
  }
  switch (key) {
  case KeyCode::Apostrophe:
    return "'";
  case KeyCode::Comma:
    return ",";
  case KeyCode::Minus:
    return "-";
  case KeyCode::Period:
    return ".";
  case KeyCode::Slash:
    return "/";
  case KeyCode::Semicolon:
    return ";";
  case KeyCode::Equal:
    return "+";
  case KeyCode::LeftBracket:
    return "[";
  case KeyCode::Backslash:
    return "\\";
  case KeyCode::RightBracket:
    return "]";
  case KeyCode::GraveAccent:
    return "`";
  case KeyCode::None:
    return "?";
  default: {
    const std::string_view name = magic_enum::enum_name(key);
    return name.empty() ? std::string("?") : std::string(name);
  }
  }
}

[[nodiscard]] inline std::optional<KeyCode>
parseTomlKeyName(std::string_view name) {
  if (name.empty() || name == "None") {
    return std::nullopt;
  }

  if (name.size() == 1) {
    const char c = name[0];
    if (c >= 'A' && c <= 'Z') {
      return static_cast<KeyCode>(static_cast<int32_t>(KeyCode::A) + (c - 'A'));
    }
    if (c >= 'a' && c <= 'z') {
      return static_cast<KeyCode>(static_cast<int32_t>(KeyCode::A) + (c - 'a'));
    }
    if (c >= '0' && c <= '9') {
      return static_cast<KeyCode>(static_cast<int32_t>(KeyCode::Num0) + (c - '0'));
    }
    switch (c) {
    case ' ':
      return KeyCode::Space;
    case '\'':
      return KeyCode::Apostrophe;
    case ',':
      return KeyCode::Comma;
    case '-':
      return KeyCode::Minus;
    case '.':
      return KeyCode::Period;
    case '/':
      return KeyCode::Slash;
    case ';':
      return KeyCode::Semicolon;
    case '=':
    case '+':
      return KeyCode::Equal;
    case '[':
      return KeyCode::LeftBracket;
    case '\\':
      return KeyCode::Backslash;
    case ']':
      return KeyCode::RightBracket;
    case '`':
      return KeyCode::GraveAccent;
    default:
      return std::nullopt;
    }
  }

  if (const auto parsed = magic_enum::enum_cast<KeyCode>(name)) {
    if (*parsed != KeyCode::None) {
      return parsed;
    }
  }
  return std::nullopt;
}

[[nodiscard]] inline std::string_view formatMouseButton(MouseButton btn) noexcept {
  switch (btn) {
  case MouseButton::Left:
    return "LMB";
  case MouseButton::Right:
    return "RMB";
  case MouseButton::Middle:
    return "MMB";
  case MouseButton::Button4:
    return "Mouse4";
  case MouseButton::Button5:
    return "Mouse5";
  case MouseButton::Button6:
    return "Mouse6";
  case MouseButton::Button7:
    return "Mouse7";
  case MouseButton::Button8:
    return "Mouse8";
  default:
    return "Mouse?";
  }
}

[[nodiscard]] inline std::string formatKeyCode(KeyCode key) {
  if (key >= KeyCode::A && key <= KeyCode::Z) {
    return std::string(1, static_cast<char>(
                              'A' + (static_cast<int32_t>(key) -
                                     static_cast<int32_t>(KeyCode::A))));
  }
  if (key >= KeyCode::Num0 && key <= KeyCode::Num9) {
    return std::string(1, static_cast<char>(
                              '0' + (static_cast<int32_t>(key) -
                                     static_cast<int32_t>(KeyCode::Num0))));
  }
  if (key >= KeyCode::KP0 && key <= KeyCode::KP9) {
    return std::string("Num") +
           static_cast<char>('0' + (static_cast<int32_t>(key) -
                                    static_cast<int32_t>(KeyCode::KP0)));
  }

  switch (key) {
  case KeyCode::Equal:
    return "+";
  case KeyCode::Minus:
    return "-";
  case KeyCode::LeftBracket:
    return "[";
  case KeyCode::RightBracket:
    return "]";
  case KeyCode::Apostrophe:
    return "'";
  case KeyCode::Comma:
    return ",";
  case KeyCode::Period:
    return ".";
  case KeyCode::Slash:
    return "/";
  case KeyCode::Semicolon:
    return ";";
  case KeyCode::Backslash:
    return "\\";
  case KeyCode::GraveAccent:
    return "`";
  case KeyCode::Delete:
    return "Del";
  case KeyCode::Escape:
    return "Esc";
  case KeyCode::PageUp:
    return "PgUp";
  case KeyCode::PageDown:
    return "PgDn";
  case KeyCode::KPDecimal:
    return "Num.";
  case KeyCode::KPDivide:
    return "Num/";
  case KeyCode::KPMultiply:
    return "Num*";
  case KeyCode::KPSubtract:
    return "Num-";
  case KeyCode::KPAdd:
    return "Num+";
  case KeyCode::KPEnter:
    return "NumEnter";
  case KeyCode::KPEqual:
    return "Num=";
  case KeyCode::None:
    return "";
  default: {
    const std::string_view name = magic_enum::enum_name(key);
    return name.empty() ? std::string("?") : std::string(name);
  }
  }
}

[[nodiscard]] inline std::string formatShortcut(KeyCode key,
                                                MouseButton mouse_button,
                                                KeyMod mods, bool is_mouse) {
  std::string out;
  const KeyMod masked = mods & kPrimaryMods;
  if (hasMod(masked, KeyMod::Control)) out += "Ctrl+";
  if (hasMod(masked, KeyMod::Shift)) out += "Shift+";
  if (hasMod(masked, KeyMod::Alt)) out += "Alt+";
  if (hasMod(masked, KeyMod::Super)) out += "Super+";

  if (is_mouse) {
    out += formatMouseButton(mouse_button);
    return out;
  }

  const std::string key_str = formatKeyCode(key);
  if (!key_str.empty()) {
    out += key_str;
  } else if (!out.empty() && out.back() == '+') {
    out.pop_back();
  }
  return out;
}

} // namespace MapEditor::Core
