#include "Application/MapTabManager.h"
#include "Controllers/HotkeyController.h"
#include "Core/KeyCodes.h"
#include "Domain/HotkeyActionIds.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/HotkeyRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/ImGuiKeyMap.h"
#include "UI/Widgets/HotkeyEditorModal.h"
#include "UI/Windows/IngameBoxWindow.h"

#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <magic_enum/magic_enum.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace {

using MapEditor::Core::KeyCode;
using MapEditor::Core::KeyMod;
using MapEditor::Core::MouseButton;
using MapEditor::Domain::HotkeyBinding;
using MapEditor::Domain::HotkeyBindingMap;
using MapEditor::IO::HotkeyTomlReader;
using MapEditor::Services::HotkeyRegistry;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

void testKeyCodeAndMagicEnumRoundtrip() {
  require(magic_enum::enum_name(KeyCode::None) == "None",
          "magic_enum must resolve KeyCode::None");
  require(magic_enum::enum_name(KeyCode::A) == "A",
          "magic_enum must resolve KeyCode::A");
  require(magic_enum::enum_name(KeyCode::Space) == "Space",
          "magic_enum must resolve KeyCode::Space");
  require(magic_enum::enum_name(KeyCode::Escape) == "Escape",
          "magic_enum must resolve KeyCode::Escape");
  require(magic_enum::enum_name(KeyCode::F9) == "F9",
          "magic_enum must resolve KeyCode::F9");
  require(magic_enum::enum_name(KeyCode::F25) == "F25",
          "magic_enum must resolve KeyCode::F25 (> 256 range)");
  require(magic_enum::enum_name(KeyCode::Menu) == "Menu",
          "magic_enum must resolve KeyCode::Menu (348)");

  require(magic_enum::enum_cast<KeyCode>("PageDown") == KeyCode::PageDown,
          "magic_enum::enum_cast PageDown");
  require(magic_enum::enum_cast<KeyCode>("KPEnter") == KeyCode::KPEnter,
          "magic_enum::enum_cast KPEnter");
  require(magic_enum::enum_cast<KeyCode>("Menu") == KeyCode::Menu,
          "magic_enum::enum_cast Menu");

  for (const KeyCode code : magic_enum::enum_values<KeyCode>()) {
    const ImGuiKey im_key = MapEditor::UI::toImGuiKey(code);
    if (code == KeyCode::None || code == KeyCode::F25) {
      require(im_key == ImGuiKey_None,
              "KeyCode::None and KeyCode::F25 must map to ImGuiKey_None");
      continue;
    }
    require(im_key != ImGuiKey_None,
            "Every supported KeyCode must map to a valid ImGuiKey");
    require(MapEditor::UI::fromImGuiKey(im_key) == code,
            "KeyCode <-> ImGuiKey roundtrip mismatch");
  }

  constexpr KeyMod all_mods =
      KeyMod::Control | KeyMod::Shift | KeyMod::Alt | KeyMod::Super;
  const ImGuiKeyChord chord = MapEditor::UI::toImGuiMods(all_mods);
  require(MapEditor::UI::fromImGuiMods(chord) == all_mods,
          "KeyMod <-> ImGuiKeyChord roundtrip mismatch");
  require(MapEditor::Core::hasMod(all_mods, KeyMod::Control) &&
              MapEditor::Core::hasMod(all_mods, KeyMod::Shift) &&
              MapEditor::Core::hasMod(all_mods, KeyMod::Alt) &&
              MapEditor::Core::hasMod(all_mods, KeyMod::Super),
          "KeyMod::hasMod failed");
}

void testHotkeyTomlRoundtrip() {
  const fs::path bundled_path =
      fs::path(KEYCODE_HOTKEY_TESTS_SOURCE_DIR).parent_path() / "data" /
      "hotkeys.toml";
  HotkeyBindingMap original;
  require(HotkeyTomlReader::load(bundled_path, original),
          "Failed to load data/hotkeys.toml");
  require(!original.empty(), "data/hotkeys.toml must not be empty");

  // Add a mouse binding to verify mouse serialization roundtrip too.
  original["TEST_MOUSE_ACTION"] = HotkeyBinding{
      "TEST_MOUSE_ACTION", KeyCode::None, KeyMod::Control | KeyMod::Alt,
      "custom", true, MouseButton::Button4};

  TestHarness::ScopedTempDir tmp("tme_hotkey_toml_roundtrip");
  const fs::path saved_path = tmp.path / "hotkeys_roundtrip.toml";
  require(HotkeyTomlReader::save(saved_path, original),
          "Failed to save roundtrip hotkeys.toml");

  HotkeyBindingMap reloaded;
  require(HotkeyTomlReader::load(saved_path, reloaded),
          "Failed to reload saved hotkeys.toml");
  require(reloaded.size() == original.size(),
          "Roundtrip hotkeys count mismatch");

  for (const auto &[id, expected] : original) {
    const auto it = reloaded.find(id);
    require(it != reloaded.end(), "Missing action after TOML roundtrip: " + id);
    const auto &actual = it->second;
    require(actual.action_id == expected.action_id &&
                actual.category == expected.category &&
                actual.is_mouse == expected.is_mouse &&
                actual.key == expected.key &&
                actual.mods == expected.mods &&
                (!actual.is_mouse ||
                 actual.mouse_button == expected.mouse_button),
            "TOML roundtrip mismatch for action: " + id);
  }
}

void testRegistryLookupConflictAndShiftEqual() {
  HotkeyRegistry reg;
  reg.registerBinding({"ZOOM_IN", KeyCode::Equal, KeyMod::Control, "view"});
  reg.registerBinding({"BRUSH_INC_ALT", KeyCode::Equal, KeyMod::None, "brush"});
  reg.registerBinding(
      {"MOUSE_PAN", KeyCode::None, KeyMod::Alt, "view", true, MouseButton::Middle});

  // Shift+Equal falls back to unshifted Equal when no explicit Shift+Equal exists.
  const auto *plus_plain =
      reg.findByKey(KeyCode::Equal, KeyMod::Shift);
  require(plus_plain && plus_plain->action_id == "BRUSH_INC_ALT",
          "Shift+Equal must match unshifted Equal binding");
  const auto *ctrl_plus =
      reg.findByKey(KeyCode::Equal, KeyMod::Control | KeyMod::Shift);
  require(ctrl_plus && ctrl_plus->action_id == "ZOOM_IN",
          "Ctrl+Shift+Equal must match Ctrl+Equal binding");

  // Explicit Shift+Equal overrides fallback.
  reg.registerBinding(
      {"EXPLICIT_SHIFT_EQ", KeyCode::Equal, KeyMod::Shift, "custom"});
  const auto *explicit_hit = reg.findByKey(KeyCode::Equal, KeyMod::Shift);
  require(explicit_hit && explicit_hit->action_id == "EXPLICIT_SHIFT_EQ",
          "Explicit Shift+Equal must override fallback");

  require(reg.hasConflict(KeyCode::Equal, KeyMod::Control),
          "hasConflict must detect Ctrl+=");
  require(!reg.hasConflict(KeyCode::Equal, KeyMod::Control, "ZOOM_IN"),
          "hasConflict must exclude self");
  require(reg.hasMouseConflict(MouseButton::Middle, KeyMod::Alt),
          "hasMouseConflict must detect Alt+MMB");
  require(HotkeyRegistry::formatShortcut(*reg.findByAction("MOUSE_PAN")) ==
              "Alt+MMB",
          "formatShortcut must format mouse bindings cleanly");
}

void testHotkeyEditorModalAndImGuiDispatch() {
  HotkeyRegistry reg = HotkeyRegistry::createDefaults();
  MapEditor::UI::HotkeyEditorModal modal;

  // Headless state checks without ImGui context.
  modal.syncFromRegistry(reg);
  require(modal.getBindingCount() == reg.getAllBindings().size(),
          "HotkeyEditorModal must load all bindings");
  require(modal.getSelectedIndex() == 0,
          "HotkeyEditorModal must select index 0 on sync");

  modal.setPendingKey(KeyCode::K, KeyMod::Control | KeyMod::Shift);
  require(modal.getPendingKey() == KeyCode::K &&
              modal.getPendingMods() == (KeyMod::Control | KeyMod::Shift) &&
              !modal.isPendingMouse() &&
              modal.formatPendingShortcut() == "Ctrl+Shift+K",
          "HotkeyEditorModal pending key formatting mismatch");

  modal.setPendingMouse(MouseButton::Button5, KeyMod::Alt);
  require(modal.isPendingMouse() &&
              modal.getPendingMouseButton() == MouseButton::Button5 &&
              modal.formatPendingShortcut() == "Alt+Mouse5",
          "HotkeyEditorModal pending mouse formatting mismatch");

  modal.clearPending();
  require(modal.getPendingKey() == KeyCode::None &&
              modal.getPendingMods() == KeyMod::None &&
              !modal.isPendingMouse(),
          "HotkeyEditorModal::clearPending must reset pending state");

  // Headless ImGui frame checks for modal render()
  {
    TestHarness::ScopedHeadlessImGui imgui;
    modal.open(reg);
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    (void)modal.render(&reg, nullptr);
    ImGui::EndFrame();
    require(modal.isOpen(),
            "HotkeyEditorModal must remain open after initial render");

    // Verify Escape closes the modal cleanly
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    ImGui::NewFrame();
    const auto res = modal.render(&reg, nullptr);
    ImGui::EndFrame();
    require(!modal.isOpen() &&
                res == MapEditor::UI::HotkeyEditorModal::EditResult::Closed,
            "HotkeyEditorModal must close on Escape");
  }

  // HotkeyController::processImGuiInput end-to-end
  TestHarness::ScopedHeadlessImGui imgui;
  MapEditor::Services::ViewSettings view_settings;
  const bool initial_grid = view_settings.show_grid;
  MapEditor::UI::IngameBoxWindow ingame_box;
  MapEditor::AppLogic::MapTabManager tab_manager;
  MapEditor::AppLogic::HotkeyController controller(reg, view_settings, nullptr,
                                                   ingame_box, tab_manager);

  ImGuiIO &io = ImGui::GetIO();
  io.DeltaTime = 1.0f / 60.0f;
  io.WantTextInput = false;
  io.WantCaptureKeyboard = false;
  io.AddKeyEvent(ImGuiMod_Shift, true);
  io.AddKeyEvent(ImGuiKey_G, true);
  ImGui::NewFrame();
  controller.processImGuiInput(true);
  ImGui::EndFrame();
  require(view_settings.show_grid == !initial_grid,
          "processImGuiInput(Shift+G) must toggle show_grid");

  // Release keys, then verify WantTextInput blocks dispatch.
  io.AddKeyEvent(ImGuiKey_G, false);
  io.AddKeyEvent(ImGuiMod_Shift, false);
  ImGui::NewFrame();
  ImGui::EndFrame();

  io.AddKeyEvent(ImGuiMod_Shift, true);
  io.AddKeyEvent(ImGuiKey_G, true);
  ImGui::NewFrame();
  io.WantTextInput = true;
  controller.processImGuiInput(true);
  ImGui::EndFrame();
  require(view_settings.show_grid == !initial_grid,
          "processImGuiInput must ignore hotkeys when WantTextInput is true");

  // Release keys, then verify an open popup blocks dispatch.
  io.AddKeyEvent(ImGuiKey_G, false);
  io.AddKeyEvent(ImGuiMod_Shift, false);
  ImGui::NewFrame();
  io.WantTextInput = false;
  ImGui::OpenPopup("##TestModalBlock");
  ImGui::EndFrame();

  io.AddKeyEvent(ImGuiMod_Shift, true);
  io.AddKeyEvent(ImGuiKey_G, true);
  ImGui::NewFrame();
  if (ImGui::BeginPopup("##TestModalBlock")) {
    controller.processImGuiInput(true);
    ImGui::EndPopup();
  } else {
    controller.processImGuiInput(true);
  }
  ImGui::EndFrame();
  require(view_settings.show_grid == !initial_grid,
          "processImGuiInput must ignore hotkeys when a popup is open");
}

} // namespace

int main() {
  try {
    testKeyCodeAndMagicEnumRoundtrip();
    testHotkeyTomlRoundtrip();
    testRegistryLookupConflictAndShiftEqual();
    testHotkeyEditorModalAndImGuiDispatch();
    std::cout << "KeyCodeAndHotkeyTomlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "KeyCodeAndHotkeyTomlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
