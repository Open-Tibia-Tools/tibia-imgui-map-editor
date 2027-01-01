#include "Application/MapTabManager.h"
#include "Controllers/HotkeyController.h"
#include "Core/KeyCodeMagicEnum.h"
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
#include "Tests/TestEntry.h"

#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <iostream>
#include <magic_enum/magic_enum.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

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

  require(reg.findConflictAction(
              HotkeyBinding{"", KeyCode::Equal, KeyMod::Control, ""}) == "ZOOM_IN",
          "findConflictAction must detect Ctrl+=");
  require(reg.findConflictAction(
              HotkeyBinding{"", KeyCode::Equal, KeyMod::Control, ""}, "ZOOM_IN")
              .empty(),
          "findConflictAction must exclude self");
  require(reg.findConflictAction(HotkeyBinding{"", KeyCode::None, KeyMod::Alt, "",
                                               true, MouseButton::Middle}) ==
              "MOUSE_PAN",
          "findConflictAction must detect Alt+MMB");
  require(reg.findConflictAction(
              HotkeyBinding{"", KeyCode::None, KeyMod::Alt, "", true,
                            MouseButton::Middle},
              "MOUSE_PAN")
              .empty(),
          "findConflictAction must exclude self for mouse bindings");
  require(HotkeyRegistry::formatShortcut(*reg.findByAction("MOUSE_PAN")) ==
              "Alt+MMB",
          "formatShortcut must format mouse bindings cleanly");
}

void testHotkeyEditorModalAndImGuiDispatch() {
  HotkeyRegistry reg = HotkeyRegistry::createDefaults();
  reg.registerBinding({"MOUSE_CUSTOM", KeyCode::None, KeyMod::Alt, "mouse",
                       true, MouseButton::Button5});
  MapEditor::UI::HotkeyEditorModal modal;

  // Headless state checks without ImGui context.
  modal.syncFromRegistry(reg);
  require(modal.draft().bindings.size() == reg.getAllBindings().size(),
          "HotkeyEditorModal must load all bindings");
  require(modal.draft().selected_index == 0,
          "HotkeyEditorModal must select index 0 on sync");

  int mouse_index = -1;
  for (size_t i = 0; i < modal.draft().bindings.size(); ++i) {
    if (modal.draft().bindings[i].action_id == "MOUSE_CUSTOM") {
      mouse_index = static_cast<int>(i);
      break;
    }
  }
  require(mouse_index >= 0, "Expected MOUSE_CUSTOM in modal bindings");
  modal.selectIndex(mouse_index);
  require(modal.draft().pending_is_mouse &&
              modal.draft().pending_mouse_button == MouseButton::Button5 &&
              modal.draft().pending_mods == KeyMod::Alt &&
              modal.formatPendingShortcut() == "Alt+Mouse5",
          "HotkeyEditorModal pending mouse formatting mismatch");

  modal.clearPending();
  require(modal.draft().pending_key == KeyCode::None &&
              modal.draft().pending_mods == KeyMod::None &&
              !modal.draft().pending_is_mouse,
          "HotkeyEditorModal::clearPending must reset pending state");

  // Headless ImGui frame checks for modal render(), physical key capture & Escape close
  {
    TestHarness::ScopedHeadlessImGui imgui;
    modal.open(reg);
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    (void)modal.render(&reg);
    ImGui::EndFrame();
    require(modal.isOpen(),
            "HotkeyEditorModal must remain open after initial render");

    // Capture physical Ctrl+Shift+K inside live modal render()
    ImGuiIO &modal_io = ImGui::GetIO();
    modal_io.AddKeyEvent(ImGuiMod_Ctrl, true);
    modal_io.AddKeyEvent(ImGuiMod_Shift, true);
    modal_io.AddKeyEvent(ImGuiKey_K, true);
    ImGui::NewFrame();
    (void)modal.render(&reg);
    ImGui::EndFrame();
    modal_io.AddKeyEvent(ImGuiKey_K, false);
    modal_io.AddKeyEvent(ImGuiMod_Shift, false);
    modal_io.AddKeyEvent(ImGuiMod_Ctrl, false);
    require(modal.draft().pending_key == KeyCode::K &&
                modal.draft().pending_mods == (KeyMod::Control | KeyMod::Shift) &&
                !modal.draft().pending_is_mouse &&
                modal.formatPendingShortcut() == "Ctrl+Shift+K",
            "HotkeyEditorModal physical key capture formatting mismatch");

    // Verify Escape closes the modal cleanly
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    ImGui::NewFrame();
    const auto res = modal.render(&reg);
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

void testHotkeyRegistryFreshMissingAndCorruptedRecovery() {
  const HotkeyRegistry defaults = HotkeyRegistry::createDefaults();
  require(!defaults.getAllBindings().empty(),
          "HotkeyRegistry::createDefaults must be non-empty");

  TestHarness::ScopedTempDir tmp("tme_hotkey_registry_recovery");

  // 1. Fresh startup: missing hotkeys.toml creates defaults on disk cleanly.
  const fs::path fresh_path = tmp.path / "fresh_hotkeys.toml";
  require(!fs::exists(fresh_path), "Fresh path must not exist before test");
  const HotkeyRegistry fresh_reg = HotkeyRegistry::loadOrCreateDefaults(fresh_path);
  require(fs::exists(fresh_path),
          "loadOrCreateDefaults must persist fresh hotkeys.toml");
  require(fresh_reg.getAllBindings().size() == defaults.getAllBindings().size(),
          "Fresh registry binding count must match defaults");
  const auto *fresh_save =
      fresh_reg.findByAction(MapEditor::Domain::Actions::SAVE);
  require(fresh_save && fresh_save->key == KeyCode::S &&
              fresh_save->mods == KeyMod::Control,
          "Fresh registry SAVE binding mismatch");

  // Unwritable user path (parent is an existing regular file) must still return
  // in-memory defaults without throwing.
  const fs::path blocker_file = tmp.path / "not_a_directory";
  {
    std::ofstream out(blocker_file, std::ios::binary);
    require(out.is_open(), "Failed to create blocker file");
    out << "blocker\n";
  }
  const fs::path unwritable_path = blocker_file / "hotkeys.toml";
  const HotkeyRegistry mem_only =
      HotkeyRegistry::loadOrCreateDefaults(unwritable_path);
  require(mem_only.getAllBindings().size() == defaults.getAllBindings().size(),
          "Unwritable path fallback must still return full defaults");
  std::error_code unwritable_ec;
  require(!fs::exists(unwritable_path, unwritable_ec),
          "Unwritable path must not be created");

  // 2. Malformed TOML recovery: load() fails without clobbering map, and
  // loadOrCreateDefaults() recovers cleanly to defaults and rewrites valid TOML.
  const fs::path corrupt_path = tmp.path / "corrupt_hotkeys.toml";
  {
    std::ofstream out(corrupt_path, std::ios::binary);
    require(out.is_open(), "Failed to create corrupt_hotkeys.toml");
    out << "version = \"1.0\"\n[bindings.file\nNEW_MAP = { broken = [ }\n";
  }

  HotkeyBindingMap sentinel_map;
  sentinel_map["KEEP_ME"] =
      HotkeyBinding{"KEEP_ME", KeyCode::F1, KeyMod::None, "custom"};
  require(!HotkeyTomlReader::load(corrupt_path, sentinel_map),
          "Malformed TOML must return false from HotkeyTomlReader::load");
  require(sentinel_map.size() == 1u && sentinel_map.contains("KEEP_ME"),
          "Failed load must leave target HotkeyBindingMap unchanged");

  const HotkeyRegistry recovered =
      HotkeyRegistry::loadOrCreateDefaults(corrupt_path);
  require(recovered.getAllBindings().size() == defaults.getAllBindings().size(),
          "Corrupted TOML recovery must restore full default bindings");

  HotkeyBindingMap reparsed;
  require(HotkeyTomlReader::load(corrupt_path, reparsed) &&
              reparsed.size() == defaults.getAllBindings().size(),
          "Recovered hotkeys.toml on disk must reload cleanly");

  // 3. Valid TOML missing [bindings] table must also fail load() and recover.
  const fs::path no_table_path = tmp.path / "no_bindings_table.toml";
  {
    std::ofstream out(no_table_path, std::ios::binary);
    require(out.is_open(), "Failed to create no_bindings_table.toml");
    out << "version = \"1.0\"\nother = true\n";
  }
  require(!HotkeyTomlReader::load(no_table_path, sentinel_map),
          "TOML without [bindings] must return false");
  const HotkeyRegistry no_table_recovered =
      HotkeyRegistry::loadOrCreateDefaults(no_table_path);
  require(no_table_recovered.getAllBindings().size() ==
              defaults.getAllBindings().size(),
          "Missing [bindings] table must recover cleanly to defaults");

  // 4. Unknown key name in TOML must skip invalid entry and merge defaults.
  const fs::path bad_key_path = tmp.path / "bad_key_hotkeys.toml";
  {
    std::ofstream out(bad_key_path, std::ios::binary);
    require(out.is_open(), "Failed to create bad_key_hotkeys.toml");
    out << "version = \"1.0\"\n"
           "[bindings.file]\n"
           "NEW_MAP = { key = \"NotARealKey999\" }\n";
  }
  const HotkeyRegistry merged =
      HotkeyRegistry::loadOrCreateDefaults(bad_key_path);
  const auto *new_map =
      merged.findByAction(MapEditor::Domain::Actions::NEW_MAP);
  require(new_map && new_map->key == KeyCode::N &&
              new_map->mods == KeyMod::Control &&
              merged.getAllBindings().size() ==
                  defaults.getAllBindings().size(),
          "Unknown key entry must be merged from defaults cleanly");

  // 5. Save custom binding to temp path and reload round-trip cleanly.
  HotkeyRegistry customized = fresh_reg;
  customized.registerBinding({MapEditor::Domain::Actions::SAVE, KeyCode::K,
                              KeyMod::Control | KeyMod::Shift, "edit"});
  const fs::path custom_path = tmp.path / "custom_roundtrip.toml";
  require(HotkeyTomlReader::save(custom_path, customized.getAllBindings()),
          "Failed to save customized hotkeys.toml");

  const HotkeyRegistry reloaded =
      HotkeyRegistry::loadOrCreateDefaults(custom_path);
  const auto *reloaded_save =
      reloaded.findByAction(MapEditor::Domain::Actions::SAVE);
  require(reloaded_save && reloaded_save->key == KeyCode::K &&
              reloaded_save->mods == (KeyMod::Control | KeyMod::Shift) &&
              reloaded.getAllBindings().size() ==
                  defaults.getAllBindings().size(),
          "Customized hotkeys.toml save & reload round-trip mismatch");

  // 6. User hotkeys.toml takes precedence over bundled; missing/corrupt user
  // path falls back to bundled hotkeys.toml before built-in defaults.
  HotkeyRegistry bundled_custom = defaults;
  bundled_custom.registerBinding({MapEditor::Domain::Actions::SAVE, KeyCode::J,
                                  KeyMod::Control | KeyMod::Alt, "edit"});
  const fs::path bundled_custom_path = tmp.path / "bundled_hotkeys.toml";
  require(HotkeyTomlReader::save(bundled_custom_path,
                                 bundled_custom.getAllBindings()),
          "Failed to save bundled_hotkeys.toml");

  const HotkeyRegistry user_wins =
      HotkeyRegistry::loadOrCreateDefaults(custom_path, bundled_custom_path);
  const auto *user_wins_save =
      user_wins.findByAction(MapEditor::Domain::Actions::SAVE);
  require(user_wins_save && user_wins_save->key == KeyCode::K &&
              user_wins_save->mods == (KeyMod::Control | KeyMod::Shift),
          "User hotkeys.toml must take precedence over bundled hotkeys.toml");

  const fs::path missing_user_path = tmp.path / "missing_user_hotkeys.toml";
  const HotkeyRegistry bundled_fallback = HotkeyRegistry::loadOrCreateDefaults(
      missing_user_path, bundled_custom_path);
  const auto *bundled_save =
      bundled_fallback.findByAction(MapEditor::Domain::Actions::SAVE);
  require(bundled_save && bundled_save->key == KeyCode::J &&
              bundled_save->mods == (KeyMod::Control | KeyMod::Alt) &&
              !fs::exists(missing_user_path),
          "Missing user hotkeys.toml must fall back to bundled hotkeys.toml");
}

} // namespace

TME_TEST_MAIN(KeyCodeAndHotkeyTomlTests) {
  try {
    testKeyCodeAndMagicEnumRoundtrip();
    testHotkeyTomlRoundtrip();
    testRegistryLookupConflictAndShiftEqual();
    testHotkeyEditorModalAndImGuiDispatch();
    testHotkeyRegistryFreshMissingAndCorruptedRecovery();
    std::cout << "KeyCodeAndHotkeyTomlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "KeyCodeAndHotkeyTomlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
