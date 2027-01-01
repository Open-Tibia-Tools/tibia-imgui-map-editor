#include "Core/KeyCodes.h"

#include "Core/KeyCodeMagicEnum.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::Core {

std::string toTomlKeyName(KeyCode key) {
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

std::optional<KeyCode> parseTomlKeyName(std::string_view name) {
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

std::string formatKeyCode(KeyCode key) {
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

} // namespace MapEditor::Core
