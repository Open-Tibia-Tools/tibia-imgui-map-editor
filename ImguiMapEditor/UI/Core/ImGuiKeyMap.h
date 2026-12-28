#pragma once

#include "Core/KeyCodes.h"
#include <imgui.h>

namespace MapEditor::UI {

[[nodiscard]] constexpr ImGuiKey toImGuiKey(Core::KeyCode key) noexcept {
  if (key >= Core::KeyCode::A && key <= Core::KeyCode::Z) {
    return static_cast<ImGuiKey>(
        ImGuiKey_A + (static_cast<int32_t>(key) -
                      static_cast<int32_t>(Core::KeyCode::A)));
  }
  if (key >= Core::KeyCode::Num0 && key <= Core::KeyCode::Num9) {
    return static_cast<ImGuiKey>(
        ImGuiKey_0 + (static_cast<int32_t>(key) -
                      static_cast<int32_t>(Core::KeyCode::Num0)));
  }
  if (key >= Core::KeyCode::F1 && key <= Core::KeyCode::F24) {
    return static_cast<ImGuiKey>(
        ImGuiKey_F1 + (static_cast<int32_t>(key) -
                       static_cast<int32_t>(Core::KeyCode::F1)));
  }
  if (key >= Core::KeyCode::KP0 && key <= Core::KeyCode::KP9) {
    return static_cast<ImGuiKey>(
        ImGuiKey_Keypad0 + (static_cast<int32_t>(key) -
                            static_cast<int32_t>(Core::KeyCode::KP0)));
  }

  switch (key) {
  case Core::KeyCode::Space:
    return ImGuiKey_Space;
  case Core::KeyCode::Apostrophe:
    return ImGuiKey_Apostrophe;
  case Core::KeyCode::Comma:
    return ImGuiKey_Comma;
  case Core::KeyCode::Minus:
    return ImGuiKey_Minus;
  case Core::KeyCode::Period:
    return ImGuiKey_Period;
  case Core::KeyCode::Slash:
    return ImGuiKey_Slash;
  case Core::KeyCode::Semicolon:
    return ImGuiKey_Semicolon;
  case Core::KeyCode::Equal:
    return ImGuiKey_Equal;
  case Core::KeyCode::LeftBracket:
    return ImGuiKey_LeftBracket;
  case Core::KeyCode::Backslash:
    return ImGuiKey_Backslash;
  case Core::KeyCode::RightBracket:
    return ImGuiKey_RightBracket;
  case Core::KeyCode::GraveAccent:
    return ImGuiKey_GraveAccent;
  case Core::KeyCode::Escape:
    return ImGuiKey_Escape;
  case Core::KeyCode::Enter:
    return ImGuiKey_Enter;
  case Core::KeyCode::Tab:
    return ImGuiKey_Tab;
  case Core::KeyCode::Backspace:
    return ImGuiKey_Backspace;
  case Core::KeyCode::Insert:
    return ImGuiKey_Insert;
  case Core::KeyCode::Delete:
    return ImGuiKey_Delete;
  case Core::KeyCode::Right:
    return ImGuiKey_RightArrow;
  case Core::KeyCode::Left:
    return ImGuiKey_LeftArrow;
  case Core::KeyCode::Down:
    return ImGuiKey_DownArrow;
  case Core::KeyCode::Up:
    return ImGuiKey_UpArrow;
  case Core::KeyCode::PageUp:
    return ImGuiKey_PageUp;
  case Core::KeyCode::PageDown:
    return ImGuiKey_PageDown;
  case Core::KeyCode::Home:
    return ImGuiKey_Home;
  case Core::KeyCode::End:
    return ImGuiKey_End;
  case Core::KeyCode::CapsLock:
    return ImGuiKey_CapsLock;
  case Core::KeyCode::ScrollLock:
    return ImGuiKey_ScrollLock;
  case Core::KeyCode::NumLock:
    return ImGuiKey_NumLock;
  case Core::KeyCode::PrintScreen:
    return ImGuiKey_PrintScreen;
  case Core::KeyCode::Pause:
    return ImGuiKey_Pause;
  case Core::KeyCode::KPDecimal:
    return ImGuiKey_KeypadDecimal;
  case Core::KeyCode::KPDivide:
    return ImGuiKey_KeypadDivide;
  case Core::KeyCode::KPMultiply:
    return ImGuiKey_KeypadMultiply;
  case Core::KeyCode::KPSubtract:
    return ImGuiKey_KeypadSubtract;
  case Core::KeyCode::KPAdd:
    return ImGuiKey_KeypadAdd;
  case Core::KeyCode::KPEnter:
    return ImGuiKey_KeypadEnter;
  case Core::KeyCode::KPEqual:
    return ImGuiKey_KeypadEqual;
  case Core::KeyCode::LeftShift:
    return ImGuiKey_LeftShift;
  case Core::KeyCode::LeftControl:
    return ImGuiKey_LeftCtrl;
  case Core::KeyCode::LeftAlt:
    return ImGuiKey_LeftAlt;
  case Core::KeyCode::LeftSuper:
    return ImGuiKey_LeftSuper;
  case Core::KeyCode::RightShift:
    return ImGuiKey_RightShift;
  case Core::KeyCode::RightControl:
    return ImGuiKey_RightCtrl;
  case Core::KeyCode::RightAlt:
    return ImGuiKey_RightAlt;
  case Core::KeyCode::RightSuper:
    return ImGuiKey_RightSuper;
  case Core::KeyCode::Menu:
    return ImGuiKey_Menu;
  default:
    return ImGuiKey_None;
  }
}

[[nodiscard]] constexpr Core::KeyCode fromImGuiKey(ImGuiKey key) noexcept {
  if (key >= ImGuiKey_A && key <= ImGuiKey_Z) {
    return static_cast<Core::KeyCode>(
        static_cast<int32_t>(Core::KeyCode::A) + (key - ImGuiKey_A));
  }
  if (key >= ImGuiKey_0 && key <= ImGuiKey_9) {
    return static_cast<Core::KeyCode>(
        static_cast<int32_t>(Core::KeyCode::Num0) + (key - ImGuiKey_0));
  }
  if (key >= ImGuiKey_F1 && key <= ImGuiKey_F24) {
    return static_cast<Core::KeyCode>(
        static_cast<int32_t>(Core::KeyCode::F1) + (key - ImGuiKey_F1));
  }
  if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) {
    return static_cast<Core::KeyCode>(
        static_cast<int32_t>(Core::KeyCode::KP0) + (key - ImGuiKey_Keypad0));
  }

  switch (key) {
  case ImGuiKey_Space:
    return Core::KeyCode::Space;
  case ImGuiKey_Apostrophe:
    return Core::KeyCode::Apostrophe;
  case ImGuiKey_Comma:
    return Core::KeyCode::Comma;
  case ImGuiKey_Minus:
    return Core::KeyCode::Minus;
  case ImGuiKey_Period:
    return Core::KeyCode::Period;
  case ImGuiKey_Slash:
    return Core::KeyCode::Slash;
  case ImGuiKey_Semicolon:
    return Core::KeyCode::Semicolon;
  case ImGuiKey_Equal:
    return Core::KeyCode::Equal;
  case ImGuiKey_LeftBracket:
    return Core::KeyCode::LeftBracket;
  case ImGuiKey_Backslash:
    return Core::KeyCode::Backslash;
  case ImGuiKey_RightBracket:
    return Core::KeyCode::RightBracket;
  case ImGuiKey_GraveAccent:
    return Core::KeyCode::GraveAccent;
  case ImGuiKey_Escape:
    return Core::KeyCode::Escape;
  case ImGuiKey_Enter:
    return Core::KeyCode::Enter;
  case ImGuiKey_Tab:
    return Core::KeyCode::Tab;
  case ImGuiKey_Backspace:
    return Core::KeyCode::Backspace;
  case ImGuiKey_Insert:
    return Core::KeyCode::Insert;
  case ImGuiKey_Delete:
    return Core::KeyCode::Delete;
  case ImGuiKey_RightArrow:
    return Core::KeyCode::Right;
  case ImGuiKey_LeftArrow:
    return Core::KeyCode::Left;
  case ImGuiKey_DownArrow:
    return Core::KeyCode::Down;
  case ImGuiKey_UpArrow:
    return Core::KeyCode::Up;
  case ImGuiKey_PageUp:
    return Core::KeyCode::PageUp;
  case ImGuiKey_PageDown:
    return Core::KeyCode::PageDown;
  case ImGuiKey_Home:
    return Core::KeyCode::Home;
  case ImGuiKey_End:
    return Core::KeyCode::End;
  case ImGuiKey_CapsLock:
    return Core::KeyCode::CapsLock;
  case ImGuiKey_ScrollLock:
    return Core::KeyCode::ScrollLock;
  case ImGuiKey_NumLock:
    return Core::KeyCode::NumLock;
  case ImGuiKey_PrintScreen:
    return Core::KeyCode::PrintScreen;
  case ImGuiKey_Pause:
    return Core::KeyCode::Pause;
  case ImGuiKey_KeypadDecimal:
    return Core::KeyCode::KPDecimal;
  case ImGuiKey_KeypadDivide:
    return Core::KeyCode::KPDivide;
  case ImGuiKey_KeypadMultiply:
    return Core::KeyCode::KPMultiply;
  case ImGuiKey_KeypadSubtract:
    return Core::KeyCode::KPSubtract;
  case ImGuiKey_KeypadAdd:
    return Core::KeyCode::KPAdd;
  case ImGuiKey_KeypadEnter:
    return Core::KeyCode::KPEnter;
  case ImGuiKey_KeypadEqual:
    return Core::KeyCode::KPEqual;
  case ImGuiKey_LeftShift:
    return Core::KeyCode::LeftShift;
  case ImGuiKey_LeftCtrl:
    return Core::KeyCode::LeftControl;
  case ImGuiKey_LeftAlt:
    return Core::KeyCode::LeftAlt;
  case ImGuiKey_LeftSuper:
    return Core::KeyCode::LeftSuper;
  case ImGuiKey_RightShift:
    return Core::KeyCode::RightShift;
  case ImGuiKey_RightCtrl:
    return Core::KeyCode::RightControl;
  case ImGuiKey_RightAlt:
    return Core::KeyCode::RightAlt;
  case ImGuiKey_RightSuper:
    return Core::KeyCode::RightSuper;
  case ImGuiKey_Menu:
    return Core::KeyCode::Menu;
  default:
    return Core::KeyCode::None;
  }
}

[[nodiscard]] constexpr ImGuiKeyChord toImGuiMods(Core::KeyMod mods) noexcept {
  ImGuiKeyChord chord = ImGuiMod_None;
  if (Core::hasMod(mods, Core::KeyMod::Control)) chord |= ImGuiMod_Ctrl;
  if (Core::hasMod(mods, Core::KeyMod::Shift)) chord |= ImGuiMod_Shift;
  if (Core::hasMod(mods, Core::KeyMod::Alt)) chord |= ImGuiMod_Alt;
  if (Core::hasMod(mods, Core::KeyMod::Super)) chord |= ImGuiMod_Super;
  return chord;
}

[[nodiscard]] constexpr Core::KeyMod
fromImGuiMods(ImGuiKeyChord mods) noexcept {
  Core::KeyMod out = Core::KeyMod::None;
  if ((mods & ImGuiMod_Ctrl) != 0) out |= Core::KeyMod::Control;
  if ((mods & ImGuiMod_Shift) != 0) out |= Core::KeyMod::Shift;
  if ((mods & ImGuiMod_Alt) != 0) out |= Core::KeyMod::Alt;
  if ((mods & ImGuiMod_Super) != 0) out |= Core::KeyMod::Super;
  return out;
}

[[nodiscard]] inline Core::KeyMod readImGuiMods(const ImGuiIO &io) noexcept {
  Core::KeyMod out = fromImGuiMods(io.KeyMods);
  if (io.KeyCtrl) out |= Core::KeyMod::Control;
  if (io.KeyShift) out |= Core::KeyMod::Shift;
  if (io.KeyAlt) out |= Core::KeyMod::Alt;
  if (io.KeySuper) out |= Core::KeyMod::Super;
  return out;
}

} // namespace MapEditor::UI
