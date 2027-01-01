#include "Application/MapTabManager.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/House.h"
#include "Domain/SelectionSettings.h"
#include "IO/MenuBarTomlReader.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/MenuBarIcons.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/EditHouseDialog.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/MapCompatibilityPopup.h"
#include "UI/Dialogs/NewMapDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Preferences/PreferencesHotkeysTab.h"
#include "UI/PreferencesDialog.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupTitle;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findTabItemId;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::isTooltipActiveThisFrame;
using PropertiesUiTestSupport::require;

void configureVerdanaFont(ImGuiIO &io, float base_size) {
  io.Fonts->Clear();
  ImFont *primary = nullptr;
  std::error_code ec;
  const fs::path data_root = Services::StoragePaths{}.getBundledDataDir();
  for (const auto &cand : {data_root / "fonts" / "verdana.ttf",
                           fs::path("C:/Windows/Fonts/verdana.ttf")}) {
    ec.clear();
    if (fs::is_regular_file(cand, ec)) {
      ImFontConfig cfg{};
      cfg.SizePixels = base_size;
      cfg.Flags |= ImFontFlags_NoLoadError;
      primary = io.Fonts->AddFontFromFileTTF(
          Utils::fromUtf8Path(cand).c_str(), base_size, &cfg);
      if (primary != nullptr) break;
    }
  }
  if (primary == nullptr) {
    ImFontConfig cfg{};
    cfg.SizePixels = base_size;
    primary = io.Fonts->AddFontDefaultVector(&cfg);
  }
  io.FontDefault = primary;
  unsigned char *pixels = nullptr;
  int w = 0;
  int h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  io.Fonts->SetTexID(UI::toImTextureId(0xFFFF0001ULL));
  UI::Typography::setBaseSize(base_size);
}

template <typename Fn>
[[nodiscard]] std::string captureRenderedText(Fn &&fn) {
  std::string out;
  ImGui::NewFrame();
  ImGui::LogToBuffer(0);
  fn();
  if (GImGui && GImGui->LogEnabled) {
    out.assign(GImGui->LogBuffer.begin(), GImGui->LogBuffer.end());
    ImGui::LogFinish();
  }
  ImGui::Render();
  return out;
}

[[nodiscard]] ImGuiID menuSelectableId(ImGuiID parent_seed,
                                       const char *label) noexcept {
  return ImHashStr("", 0, ImHashStr(label, 0, parent_seed));
}

[[nodiscard]] ImGuiID mainMenuItemSeed(ImGuiWindow *bar_win,
                                       int menu_idx) noexcept {
  return ImHashData(&menu_idx, sizeof(menu_idx), bar_win->GetID("##MenuBar"));
}

Domain::MenuBarDefinition loadTestMenuBarDefinition() {
  std::error_code ec;
  const Services::StoragePaths sp;
  const fs::path cwd = fs::current_path(ec);
  const fs::path exe = sp.getExecutableDir();
  for (const fs::path &cand : {sp.findBundledMenuBarToml(),
                               cwd / "data" / "menubar.toml",
                               cwd / ".." / "data" / "menubar.toml",
                               exe / ".." / "data" / "menubar.toml",
                               exe / ".." / ".." / "data" / "menubar.toml"}) {
    ec.clear();
    if (!cand.empty() && fs::is_regular_file(cand, ec)) {
      auto res = IO::MenuBarTomlReader::loadFromFile(cand);
      if (res.success) return std::move(res.definition);
    }
  }

  constexpr std::string_view kFallbackToml = R"toml(
version = "1.0"
[[menu]]
name = "File"
items = [
  { action = "NEW", name = "New...", icon = "file", help = "Create a new map." },
  { submenu = "file.import", name = "Import", icon = "file-import", requires_session = true },
  { submenu = "file.export", name = "Export", icon = "file-export", requires_session = true },
  { special = "RECENT_FILES", name = "Recent Files", icon = "clock-rotate-left" },
]
[[submenu]]
id = "file.import"
items = [{ action = "IMPORT_MAP", name = "Import Map...", icon = "map", help = "Import map." }]
[[submenu]]
id = "file.export"
items = [{ action = "EXPORT_MINIMAP", name = "Export Minimap...", icon = "map", help = "Export minimap." }]
[[menu]]
name = "Map"
items = [{ submenu = "map.convert_id", name = "Convert Map ID (imgui)", icon = "right-left", requires_session = true }]
[[submenu]]
id = "map.convert_id"
items = [{ action = "CONVERT_TO_SERVER_ID", name = "To Server ID...", icon = "server", help = "Convert." }]
)toml";
  auto res = IO::MenuBarTomlReader::loadFromString(kFallbackToml, "fallback.toml");
  require(res.success, "Fallback menubar.toml parse failed: " + res.error);
  return std::move(res.definition);
}

void testMapCompatibilityPopupDynamicWidthAt15And20Pt() {
  for (const float font_pt : {15.0f, 20.0f}) {
    for (const bool intent_mismatch : {false, true}) {
      TestHarness::ScopedHeadlessImGui imgui(ImVec2(1600.0f, 900.0f));
      configureVerdanaFont(ImGui::GetIO(), font_pt);

      UI::MapCompatibilityPopup popup;
      UI::MapCompatibilityResult compat{};
      compat.compatible = false;
      compat.intent_mismatch = intent_mismatch;
      compat.map_items_major = 4;
      compat.map_items_minor = 4;
      compat.client_version = 1098;
      compat.client_items_major = 3;
      compat.client_items_minor = 57;
      compat.expected_spawn_mode = Domain::SpawnStorageMode::Unified;
      compat.incoming_spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      compat.incoming_zone_system = std::string(Domain::ZoneSystems::kCanary);
      popup.show(compat, Utils::toUtf8Path("world.otbm"));

      auto step = [&]() { TestHarness::runImGuiFrame([&]() { popup.render(); }); };
      step();
      step();

      const std::string rendered = captureRenderedText([&]() { popup.render(); });
      ImGuiWindow *win = findWindowContaining("Map Compatibility Warning");
      require(win != nullptr, "MapCompatibilityPopup window must exist");

      float required_w = 0.0f;
      TestHarness::runImGuiFrame([&]() {
        UI::Typography::ScopedFont body_font(UI::Typography::Role::Body);
        if (intent_mismatch) {
          const std::array<UI::Utils::ModalButtonSpec, 2> btns{{
              {.label = ICON_FA_SLIDERS " Switch Client",
               .emphasis = UI::Utils::ModalButtonEmphasis::PrimaryAccent},
              {.label = ICON_FA_XMARK " Cancel",
               .emphasis = UI::Utils::ModalButtonEmphasis::SubtleDismiss},
          }};
          required_w = UI::Utils::computePatternAFooterMinWidth(btns, 120.0f);
        } else {
          const std::array<UI::Utils::ModalButtonSpec, 3> btns{{
              {.label = ICON_FA_SLIDERS " Configure Client",
               .emphasis = UI::Utils::ModalButtonEmphasis::PrimaryAccent},
              {.label = ICON_FA_BOLT " Force Load",
               .emphasis = UI::Utils::ModalButtonEmphasis::WarningAccent},
              {.label = ICON_FA_XMARK " Cancel",
               .emphasis = UI::Utils::ModalButtonEmphasis::SubtleDismiss},
          }};
          required_w = UI::Utils::computePatternAFooterMinWidth(btns, 120.0f);
        }
      });

      require(win->Size.x >= required_w - 0.5f && win->Size.x >= 540.0f - 0.5f,
              std::format("MapCompatibilityPopup width {:.1f} < required {:.1f} at {:.0f}pt",
                          win->Size.x, required_w, font_pt));

      if (intent_mismatch) {
        require(rendered.find("Switch Client") != std::string::npos &&
                    rendered.find("Close All & Switch Client") == std::string::npos,
                "Intent mismatch CTA must be shortened to 'Switch Client'");
      } else {
        require(rendered.find("Configure Client") != std::string::npos &&
                    rendered.find("Configure / Switch Client") == std::string::npos,
                "Version mismatch CTA must be shortened to 'Configure Client'");

        const float footer_y =
            win->Pos.y + win->Size.y - ImGui::GetStyle().WindowPadding.y -
            ImGui::GetFrameHeight() * 0.5f;
        bool saw_force_tip = false;
        for (float x = win->Pos.x + 12.0f; x < win->Pos.x + win->Size.x - 12.0f;
             x += 20.0f) {
          ImGui::GetIO().AddMousePosEvent(x, footer_y);
          step();
          const std::string tip = captureRenderedText([&]() { popup.render(); });
          if (isTooltipActiveThisFrame() &&
              tip.find("Mismatched item definitions") != std::string::npos) {
            saw_force_tip = true;
            break;
          }
        }
        require(saw_force_tip,
                "Hovering Force Load must display the mismatched-items risk tooltip");
      }
    }
  }
  std::cout << "[PASS] MapCompatibilityPopup dynamic width (15pt & 20pt) & tooltips\n";
}

void testClientConfigurationImportErrorTitle() {
  TestSupport::IsolatedStorageEnv iso("tme_modal_client_cfg_import_err");
  const fs::path bad_toml = iso.tmp.path / "broken_profile.toml";
  {
    std::ofstream out(bad_toml, std::ios::binary | std::ios::trunc);
    out << "name = [invalid toml syntax\n";
  }

  Services::ClientVersionRegistry registry(iso.storage_paths);
  Presentation::ClientConfigurationController ctrl;
  ctrl.init(&registry, nullptr, nullptr);
  ctrl.open(0);

  TestSupport::MockFileDialogService fake_dialog;
  fake_dialog.setNextOpenPath(bad_toml);
  UI::ClientConfigurationDialog dialog;
  dialog.setFileDialogService(&fake_dialog);

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  configureVerdanaFont(ImGui::GetIO(), 15.0f);

  auto step = [&]() {
    TestHarness::runImGuiFrame([&]() { dialog.render(ctrl); });
    fake_dialog.drainMainThreadCallbacks();
  };
  step();
  step();

  ImGuiWindow *list_win = findWindowByLeaf("##client_list_pane");
  require(list_win != nullptr, "ClientListPanel child window must exist");
  activateItem(list_win, list_win->GetID(ICON_FA_FILE_IMPORT "##import_client"), step);
  step();

  const std::string rendered = captureRenderedText([&]() { dialog.render(ctrl); });
  require(ctrl.validationErrorContext() ==
              Services::ClientConfig::ClientConfigErrorContext::Import,
          "Failed TOML import must set validationErrorContext() to Import");
  ImGuiWindow *err_win = findWindowContaining("Cannot Import Configuration");
  require(err_win != nullptr && err_win->WasActive,
          "Import error modal title must be 'Cannot Import Configuration'");
  require(rendered.find("Cannot Import Configuration") != std::string::npos &&
              rendered.find("Cannot Save Configuration") == std::string::npos,
          "Import error heading must display 'Cannot Import Configuration'");

  std::string export_err;
  require(!ctrl.exportActiveProfile(iso.tmp.path / "missing_dir" / "out.toml", true, &export_err) &&
              Services::ClientConfig::clientConfigErrorTitle(ctrl.validationErrorContext()) ==
                  "Cannot Export Configuration",
          "Failed export must report 'Cannot Export Configuration'");

  ctrl.addClient();
  require(!ctrl.saveAll() &&
              Services::ClientConfig::clientConfigErrorTitle(ctrl.validationErrorContext()) ==
                  "Cannot Save Configuration",
          "Failed save must report 'Cannot Save Configuration'");

  std::cout << "[PASS] ClientConfigurationDialog dynamic Import/Export/Save error titles\n";
}

void testNewMapDialogSecTabDisablesCreateCta() {
  TestSupport::IsolatedStorageEnv iso("tme_modal_new_map_sec");
  Services::ClientVersionRegistry registry(iso.storage_paths);
  Domain::ClientVersion cv(1, 1098, "Test 10.98", 57);
  cv.setDataSource(Domain::ItemDataSource::OTB);
  cv.setClientPath(iso.tmp.path);
  require(registry.addClient(cv), "addClient failed in NewMapDialog test");

  UI::NewMapDialog dialog;
  dialog.initialize(&registry);
  int confirms = 0;
  dialog.setOnConfirm([&](const UI::NewMapPanel::State &) { ++confirms; });
  dialog.show();

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  configureVerdanaFont(ImGui::GetIO(), 15.0f);
  auto step = [&]() { TestHarness::runImGuiFrame([&]() { dialog.render(); }); };
  step();
  step();

  // Select configured client on OTBM tab so Create Map would otherwise be enabled.
  ImGuiWindow *left_win = findWindowByLeaf("##left");
  require(left_win != nullptr, "NewMapPanel ##left child must exist");
  ImGui::FocusWindow(left_win);
  ImGui::ActivateItemByID(left_win->GetID("##ver"));
  step();
  ImGui::ClearActiveID();
  ImGuiWindow *combo_popup = activePopupWindow();
  require(combo_popup != nullptr, "NewMapPanel ##ver combo popup must open");
  const int client_idx = 1;
  const ImGuiID row_scope =
      ImHashData(&client_idx, sizeof(client_idx), combo_popup->GetID("ConfiguredClients"));
  activateItem(combo_popup,
               ImHashStr("Test 10.98 (1098) [Missing files]", 0, row_scope), step);
  require(dialog.getState().selected_client_index == 1u,
          "Configured client must be selected on OTBM tab before switching to SEC");

  ImGuiWindow *content_win = findWindowByLeaf("##content");
  require(content_win != nullptr, "NewMapDialog ##content child must exist");
  const ImGuiID sec_tab_id = findTabItemId(content_win, 1);
  require(sec_tab_id != 0, "NewMapDialog SEC tab item must exist");
  activateItem(content_win, sec_tab_id, step);

  ImGuiWindow *modal_win = findWindowContaining("New Map##EditorModal");
  require(modal_win != nullptr, "NewMapDialog modal window must exist");

  const float footer_y =
      modal_win->Pos.y + modal_win->Size.y - ImGui::GetStyle().WindowPadding.y -
      ImGui::GetFrameHeight() * 0.5f;
  bool saw_sec_tooltip = false;
  float create_btn_x = 0.0f;
  for (float x = modal_win->Pos.x + modal_win->Size.x * 0.45f;
       x < modal_win->Pos.x + modal_win->Size.x - 16.0f; x += 14.0f) {
    ImGui::GetIO().AddMousePosEvent(x, footer_y);
    step();
    const std::string text = captureRenderedText([&]() { dialog.render(); });
    if (isTooltipActiveThisFrame() &&
        text.find("SEC map creation is not yet implemented") != std::string::npos) {
      saw_sec_tooltip = true;
      create_btn_x = x;
      break;
    }
  }
  require(saw_sec_tooltip,
          "Hovering disabled Create Map on SEC tab must show 'SEC map creation is not yet implemented'");

  clickScreenPos(step, create_btn_x, footer_y);
  require(confirms == 0 && dialog.isVisible(),
          "Clicking disabled Create Map on SEC tab must not fire confirmation");

  std::cout << "[PASS] NewMapDialog SEC tab disables Create Map CTA with tooltip\n";
}

void testMenuBarDisabledReasonsAndClearRecent() {
  Services::ViewSettings vs;
  Domain::SelectionSettings sel;
  AppLogic::MapTabManager tabs;
  Services::RecentLocationsService recents;
  Services::UserFeedback::FeedbackService feedback;

  Presentation::MenuBar menu_bar(vs, sel, nullptr, &tabs);
  const auto def = loadTestMenuBarDefinition();
  menu_bar.setDefinition(def);
  menu_bar.setRecentFilesService(&recents);
  menu_bar.setFeedbackSink(&feedback);

  auto checkDisabledReason = [&](const char *action_id, std::string_view substr) {
    const auto *b = menu_bar.findAction(action_id);
    require(b != nullptr && b->is_enabled && !b->is_enabled() && b->disabled_reason,
            std::string("Expected disabled action with disabled_reason: ") + action_id);
    const std::string_view reason = b->disabled_reason();
    require(reason.find(substr) != std::string_view::npos,
            std::format("Action {} reason '{}' missing '{}'", action_id, reason, substr));
  };

  for (const char *id :
       {"UNDO", "REDO", "CUT", "COPY", "PASTE", "DELETE_SELECTION", "SHOW_ZONES"}) {
    checkDisabledReason(id, "Open or create a map first");
  }

  {
    auto m = std::make_unique<Domain::ChunkedMap>();
    m->createNew(32, 32, 1098);
    tabs.openMap(std::move(m));
  }
  checkDisabledReason("UNDO", "Nothing to undo");
  checkDisabledReason("REDO", "Nothing to redo");
  checkDisabledReason("CUT", "Select one or more tiles");
  checkDisabledReason("COPY", "Select one or more tiles");
  checkDisabledReason("PASTE", "Clipboard is empty");
  checkDisabledReason("DELETE_SELECTION", "Select one or more tiles");
  checkDisabledReason("SHOW_ZONES", "zone system");

  sel.use_pixel_perfect = true;
  checkDisabledReason("BORDER_IS_GROUND", "Pixel Perfect");
  vs.show_all_floors = false;
  checkDisabledReason("SELECT_MODE_LOWER", "Show all Floors");
  checkDisabledReason("SELECT_MODE_VISIBLE", "Show all Floors");

  // Verify disabled File submenus (Import/Export) and empty Recent Files tooltip.
  (void)tabs.extractAllSessions();
  auto renderBar = [&]() {
    if (ImGui::BeginMainMenuBar()) {
      menu_bar.render();
      ImGui::EndMainMenuBar();
    }
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);
    auto step = [&]() { TestHarness::runImGuiFrame(renderBar); };
    step();
    step();

    ImGuiWindow *bar_win = findWindowContaining("##MainMenuBar");
    require(bar_win != nullptr, "MainMenuBar window must exist");
    ImGui::GetIO().AddMousePosEvent(-100.0f, -100.0f);
    step();
    activateItem(bar_win, menuSelectableId(mainMenuItemSeed(bar_win, 0), "File"), step);

    ImGuiWindow *file_popup = activePopupWindow();
    require(file_popup != nullptr, "File menu popup must open");
    bool saw_no_map_tip = false;
    bool saw_empty_recent_tip = false;
    const float mid_x =
        (file_popup->InnerRect.Min.x + file_popup->InnerRect.Max.x) * 0.5f;
    for (float y = file_popup->InnerRect.Min.y + 4.0f;
         y < file_popup->InnerRect.Max.y - 4.0f; y += 8.0f) {
      ImGui::GetIO().AddMousePosEvent(mid_x, y);
      step();
      const std::string text = captureRenderedText(renderBar);
      if (isTooltipActiveThisFrame()) {
        if (text.find("Open or create a map first.") != std::string::npos) saw_no_map_tip = true;
        if (text.find("No recent files yet.") != std::string::npos) saw_empty_recent_tip = true;
      }
    }
    require(saw_no_map_tip && saw_empty_recent_tip,
            "Disabled File submenus and empty Recent Files must show explanatory tooltips");
  }

  // Verify Clear Recent Files rename and destructive confirmation flow.
  recents.addRecentMap(Utils::toUtf8Path("C:/Maps/world.otbm"), 1u);
  int recent_idx = -1;
  std::string recent_label;
  if (!def.menus.empty()) {
    for (size_t i = 0; i < def.menus[0].items.size(); ++i) {
      if (def.menus[0].items[i].special == "RECENT_FILES") {
        recent_idx = static_cast<int>(i);
        const auto glyph = Presentation::resolveMenuBarIcon(def.menus[0].items[i].icon);
        recent_label = glyph.empty()
                           ? def.menus[0].items[i].name
                           : std::format("{} {}", glyph, def.menus[0].items[i].name);
        break;
      }
    }
  }
  require(recent_idx >= 0, "RECENT_FILES entry must exist in File menu");

  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);
    auto step = [&]() { TestHarness::runImGuiFrame(renderBar); };
    step();
    step();

    auto triggerClearRecent = [&]() {
      ImGui::GetIO().AddMousePosEvent(-100.0f, -100.0f);
      step();
      ImGuiWindow *bar_win = findWindowContaining("##MainMenuBar");
      require(bar_win != nullptr, "MainMenuBar window must exist");
      activateItem(bar_win, menuSelectableId(mainMenuItemSeed(bar_win, 0), "File"), step);

      ImGuiWindow *file_popup = activePopupWindow();
      require(file_popup != nullptr, "File menu popup must open");
      activateItem(file_popup,
                   menuSelectableId(file_popup->GetID(recent_idx), recent_label.c_str()),
                   step);

      ImGuiWindow *recent_popup = activePopupWindow();
      require(recent_popup != nullptr && recent_popup != file_popup,
              "Recent Files submenu popup must open");
      const std::string sub_text = captureRenderedText(renderBar);
      require(sub_text.find("Clear Recent Files") != std::string::npos &&
                  sub_text.find("Clear Recent Files (imgui)") == std::string::npos,
              "Clear Recent Files label must omit '(imgui)' suffix");
      activateItem(recent_popup,
                   menuSelectableId(recent_popup->IDStack.back(),
                                    ICON_FA_TRASH " Clear Recent Files"),
                   step);
    };

    triggerClearRecent();
    require(recents.getRecentMaps().empty() && !feedback.hasPendingModals(),
            "Clear Recent Files must clear list immediately without nagging modal");
    const auto st = feedback.activeStatus();
    require(st.has_value() && st->summary == "Cleared recent files list",
            "Clear Recent Files must post status notice");
  }
  std::cout << "[PASS] MenuBar disabled reasons & immediate Clear Recent Files\n";
}

void testFilePanelTooltipsAndCloseShortcut() {
  UI::Ribbon::FilePanel panel;
  bool busy = false;
  panel.SetCheckLoadingCallback([&]() { return busy; });

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1000.0f, 300.0f));
  configureVerdanaFont(ImGui::GetIO(), 15.0f);
  auto renderHost = [&]() {
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(640.0f, 100.0f), ImGuiCond_Always);
    if (ImGui::Begin("FilePanelTestHost")) {
      panel.Render();
    }
    ImGui::End();
  };
  auto step = [&]() { TestHarness::runImGuiFrame(renderHost); };

  auto scanRowTooltips = [&]() {
    step();
    ImGuiWindow *win = findWindowContaining("FilePanelTestHost");
    require(win != nullptr, "FilePanel host window must exist");
    const float row_y = win->InnerRect.Min.y + ImGui::GetStyle().WindowPadding.y +
                        ImGui::GetFrameHeight() * 0.5f;
    std::string collected;
    for (float x = win->InnerRect.Min.x + 6.0f; x < win->InnerRect.Max.x - 6.0f;
         x += 12.0f) {
      ImGui::GetIO().AddMousePosEvent(x, row_y);
      step();
      const std::string txt = captureRenderedText(renderHost);
      if (isTooltipActiveThisFrame()) {
        collected += txt;
        collected.push_back('\n');
      }
    }
    return collected;
  };

  panel.SetHasActiveSession(false);
  busy = false;
  const std::string no_map_tips = scanRowTooltips();
  require(no_map_tips.find("No active map") != std::string::npos &&
              no_map_tips.find("Operation in progress") == std::string::npos,
          "FilePanel without active map must show 'No active map'");

  panel.SetHasActiveSession(true);
  busy = true;
  const std::string busy_tips = scanRowTooltips();
  require(busy_tips.find("Operation in progress") != std::string::npos &&
              busy_tips.find("No active map") == std::string::npos,
          "FilePanel during blocking job must show 'Operation in progress'");

  panel.SetHasActiveSession(true);
  busy = false;
  const std::string active_tips = scanRowTooltips();
  require(active_tips.find("Close current map (Ctrl+Q)") != std::string::npos &&
              active_tips.find("Ctrl+W") == std::string::npos,
          "FilePanel Close tooltip must display Ctrl+Q instead of stale Ctrl+W");

  std::cout << "[PASS] FilePanel tooltips (no map vs busy) & Ctrl+Q shortcut\n";
}

void testResetAllHotkeysConfirmation() {
  TestHarness::ScopedTempDir tmp("tme_modal_reset_hotkeys");
  const fs::path hotkeys_path = tmp.path / "hotkeys.toml";

  Services::HotkeyRegistry registry = Services::HotkeyRegistry::createDefaults();
  registry.setUserConfigPath(hotkeys_path);
  const auto *default_save = registry.findByAction(Domain::Actions::SAVE);
  require(default_save != nullptr && default_save->key == Core::KeyCode::S,
          "Default SAVE hotkey must be S");

  Domain::HotkeyBinding custom_save = *default_save;
  custom_save.key = Core::KeyCode::F9;
  custom_save.mods = Core::KeyMod::Control | Core::KeyMod::Shift;
  registry.registerBinding(custom_save);
  require(registry.saveToUserConfig(), "Initial saveToUserConfig failed");

  Services::UserFeedback::FeedbackService feedback;
  UI::PreferencesHotkeysTab tab;
  tab.setHotkeyRegistry(&registry);
  tab.setFeedbackSink(&feedback);

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  configureVerdanaFont(ImGui::GetIO(), 15.0f);
  auto renderHost = [&]() {
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(640.0f, 520.0f), ImGuiCond_Always);
    if (ImGui::Begin("HotkeysTabHost")) {
      tab.render();
    }
    ImGui::End();
  };
  auto step = [&]() { TestHarness::runImGuiFrame(renderHost); };
  step();
  step();

  ImGuiWindow *host_win = findWindowContaining("HotkeysTabHost");
  require(host_win != nullptr, "HotkeysTab host window must exist");
  const ImGuiID reset_id =
      host_win->GetID(ICON_FA_ROTATE_LEFT " Reset All to Defaults");

  activateItem(host_win, reset_id, step);
  require(registry.findByAction(Domain::Actions::SAVE)->key == Core::KeyCode::F9,
          "Reset All to Defaults must not reset hotkeys before user confirms");

  const auto front = feedback.frontModal();
  require(front != nullptr &&
              front->kind == Services::UserFeedback::ModalKind::Choice &&
              front->title == "Reset All Hotkeys" &&
              front->options.size() == 2u &&
              front->options[0].label == "Reset All" &&
              front->options[0].emphasis ==
                  Core::UserFeedback::ButtonEmphasis::DestructiveAccent &&
              front->options[1].label == "Cancel" &&
              front->options[1].emphasis ==
                  Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
          "Reset All to Defaults must queue destructive [Reset All] [Cancel] ChoiceRequest");

  require(feedback.resolveFrontChoice(1u, front->id) &&
              registry.findByAction(Domain::Actions::SAVE)->key == Core::KeyCode::F9,
          "Cancelling Reset All Hotkeys must preserve custom hotkeys");

  activateItem(host_win, reset_id, step);
  const auto front2 = feedback.frontModal();
  require(front2 != nullptr && feedback.resolveFrontChoice(0u, front2->id) &&
              registry.findByAction(Domain::Actions::SAVE)->key == Core::KeyCode::S,
          "Confirming Reset All Hotkeys must restore default SAVE shortcut");

  const auto reloaded = Services::HotkeyRegistry::loadOrCreateDefaults(hotkeys_path);
  require(reloaded.findByAction(Domain::Actions::SAVE)->key == Core::KeyCode::S,
          "Confirmed Reset All Hotkeys must persist defaults to hotkeys.toml");

  std::cout << "[PASS] Reset All Hotkeys destructive confirmation & persistence\n";
}

void testModalStackingOverWorkDialogsAndPreferencesEscape() {
  TestHarness::ScopedTempDir tmp("tme_modal_stacking");

  // 1. ExportMinimapDialog + FeedbackModalHost rendered in the SAME frame (P0-2)
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);

    Domain::ChunkedMap map;
    map.createNew(32, 32, 1098);
    UI::ExportMinimapDialog export_dlg;
    export_dlg.show(Utils::fromUtf8Path(tmp.path), "minimap", 7);

    Services::UserFeedback::FeedbackService feedback;
    UI::FeedbackModalHost modal_host;
    UI::ExportMinimapDialog::Result last_res = UI::ExportMinimapDialog::Result::None;

    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() {
        last_res = export_dlg.render(&map);
        modal_host.render(feedback);
      });
    };
    step();
    step();
    require(export_dlg.isOpen() && last_res == UI::ExportMinimapDialog::Result::None,
            "ExportMinimapDialog must open before overwrite prompt");

    Core::ScopedOwner owner;
    bool overwrite_confirmed = false;
    bool prompt_escaped = false;
    Core::UserFeedback::ChoiceRequest req;
    req.severity = Core::UserFeedback::Severity::Warning;
    req.priority = Core::UserFeedback::ModalPriority::Front;
    req.title = "Overwrite Existing Files";
    req.message = "Overwrite existing minimap files?";
    req.owner_token = owner.token();
    req.options.push_back({.label = "Overwrite",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
                           .on_selected = [&]() { overwrite_confirmed = true; }});
    req.options.push_back({.label = "Cancel",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
                           .on_selected = [&]() { prompt_escaped = true; }});
    req.on_escape = [&]() { prompt_escaped = true; };
    feedback.requestChoice(std::move(req));

    for (int i = 0; i < 4; ++i) {
      step();
      require(export_dlg.isOpen() &&
                  last_res == UI::ExportMinimapDialog::Result::None &&
                  modal_host.isModalOpen() && activePopupWindow() != nullptr,
              "ExportMinimapDialog must remain open and never emit Cancelled while FeedbackModalHost is open over it");
    }

    // Pressing Esc dismisses ONLY FeedbackModalHost; ExportMinimapDialog stays open!
    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
    step();
    require(prompt_escaped && !overwrite_confirmed && !modal_host.isModalOpen() &&
                export_dlg.isOpen() &&
                last_res == UI::ExportMinimapDialog::Result::None,
            "Esc on FeedbackModalHost must not close underlying ExportMinimapDialog");
  }

  // 2. Dirty ClientConfigurationDialog + FeedbackModalHost rendered in the SAME frame (P0-1)
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);

    TestSupport::IsolatedStorageEnv cfg_iso("tme_modal_stack_client_cfg");
    Services::ClientVersionRegistry registry(cfg_iso.storage_paths);
    Presentation::ClientConfigurationController ctrl;
    ctrl.init(&registry, nullptr, nullptr);
    ctrl.open(0);
    ctrl.addClient(); // mark dirty

    UI::ClientConfigurationDialog cfg_dlg;
    Services::UserFeedback::FeedbackService feedback;
    UI::FeedbackModalHost modal_host;

    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() {
        cfg_dlg.render(ctrl);
        modal_host.render(feedback);
      });
    };
    step();
    step();
    require(ctrl.status().is_open && ctrl.status().has_dirty,
            "ClientConfigurationDialog must open in dirty state");

    bool cancelled = false;
    Core::UserFeedback::ChoiceRequest req;
    req.severity = Core::UserFeedback::Severity::Warning;
    req.priority = Core::UserFeedback::ModalPriority::Front;
    req.title = "Unsaved Changes";
    req.message = "Save Client Configuration before closing?";
    req.options.push_back({.label = "Cancel",
                           .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
                           .on_selected = [&]() { cancelled = true; }});
    req.on_escape = [&]() { cancelled = true; };
    feedback.requestChoice(std::move(req));

    for (int i = 0; i < 4; ++i) {
      step();
      require(ctrl.status().is_open && modal_host.isModalOpen() &&
                  activePopupWindow() != nullptr,
              "ClientConfigurationDialog must not evict FeedbackModalHost across frames (P0-1)");
    }

    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
    step();
    require(cancelled && !modal_host.isModalOpen() && ctrl.status().is_open,
            "Esc on FeedbackModalHost must leave ClientConfigurationDialog open");
  }

  // 3. PreferencesDialog + HotkeyEditorModal + FeedbackModalHost + Esc isolation (P0-3, P1-1)
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);

    Services::HotkeyRegistry hotkey_reg = Services::HotkeyRegistry::createDefaults();
    hotkey_reg.setUserConfigPath(tmp.path / "stack_hotkeys.toml");
    Services::UserFeedback::FeedbackService feedback;
    UI::PreferencesDialog prefs;
    prefs.setHotkeyRegistry(&hotkey_reg);
    prefs.setFeedbackSink(&feedback);
    prefs.show();

    UI::FeedbackModalHost modal_host;
    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() {
        (void)prefs.render();
        modal_host.render(feedback);
      });
    };
    step();
    step();

    ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
    require(prefs_win != nullptr && prefs.isOpen(), "PreferencesDialog must open");
    const ImGuiID hotkeys_tab_id = findTabItemId(prefs_win, 1);
    require(hotkeys_tab_id != 0, "Hotkeys tab item must exist");
    activateItem(prefs_win, hotkeys_tab_id, step);

    ImGuiWindow *hotkeys_body = findWindowByLeaf("##PrefsHotkeysBody");
    require(hotkeys_body != nullptr, "##PrefsHotkeysBody must exist");
    activateItem(hotkeys_body,
                 hotkeys_body->GetID(ICON_FA_KEYBOARD " Open Keyboard Editor"),
                 step);
    step();

    ImGuiWindow *hk_win = findWindowContaining("###HotkeyEditorModal");
    require(hk_win != nullptr && prefs.isOpen(),
            "HotkeyEditorModal must open alongside PreferencesDialog");

    // P1-1: Esc on HotkeyEditorModal closes ONLY HotkeyEditorModal, NOT PreferencesDialog!
    ImGui::FocusWindow(hk_win);
    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
    step();
    require(prefs.isOpen() && !feedback.hasPendingModals(),
            "Esc in HotkeyEditorModal must NOT double-close PreferencesDialog (P1-1)");
    ImGuiWindow *hk_after_close = findWindowContaining("###HotkeyEditorModal");
    require(hk_after_close == nullptr || !hk_after_close->Active,
            "HotkeyEditorModal must be closed after Esc");

    // Re-open HotkeyEditorModal, dirty it, and verify:
    // 1) FeedbackModalHost stacks cleanly over BOTH PreferencesDialog and HotkeyEditorModal.
    hotkeys_body = findWindowByLeaf("##PrefsHotkeysBody");
    activateItem(hotkeys_body,
                 hotkeys_body->GetID(ICON_FA_KEYBOARD " Open Keyboard Editor"),
                 step);
    step();
    hk_win = findWindowContaining("###HotkeyEditorModal");
    require(hk_win != nullptr && hk_win->Active,
            "Re-opened HotkeyEditorModal must be active");
    ImGui::FocusWindow(hk_win);
    ImGuiIO &io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiMod_Shift, true);
    io.AddKeyEvent(ImGuiKey_K, true);
    step();
    io.AddKeyEvent(ImGuiKey_K, false);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    step();
    const std::string hk_text = captureRenderedText([&]() {
      (void)prefs.render();
      modal_host.render(feedback);
    });
    require(hk_text.find("(unsaved)") != std::string::npos,
            "HotkeyEditorModal footer must indicate unsaved draft after Ctrl+Shift+K");

    feedback.postAlert({
        .severity = Core::UserFeedback::Severity::Warning,
        .priority = Core::UserFeedback::ModalPriority::Front,
        .title = "Stack Check",
        .summary = "Modal stacking over Preferences + HotkeyEditor.",
        .source = "Test",
    });
    for (int i = 0; i < 3; ++i) {
      step();
      hk_win = findWindowContaining("###HotkeyEditorModal");
      require(prefs.isOpen() && modal_host.isModalOpen() &&
                  activePopupWindow() != nullptr && hk_win != nullptr &&
                  hk_win->Active,
              "PreferencesDialog + HotkeyEditorModal must stay open beneath FeedbackModalHost (P0-3)");
    }

    // Dismissing FeedbackModalHost via Esc returns to BOTH PreferencesDialog and HotkeyEditorModal
    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
    step();
    hk_win = findWindowContaining("###HotkeyEditorModal");
    require(!modal_host.isModalOpen() && prefs.isOpen() && hk_win != nullptr &&
                hk_win->Active,
            "Dismissing FeedbackModalHost must return user to open HotkeyEditorModal & PreferencesDialog");

    // 2) Esc on dirty HotkeyEditorModal closes it immediately without nagging modal, keeping Preferences open
    ImGui::FocusWindow(hk_win);
    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
    step();
    hk_after_close = findWindowContaining("###HotkeyEditorModal");
    require(!modal_host.isModalOpen() && !feedback.hasPendingModals() &&
                prefs.isOpen() &&
                (hk_after_close == nullptr || !hk_after_close->Active),
            "Esc on dirty HotkeyEditorModal must close directly without nagging modal");
  }

  // 4. Non-eviction regression: FeedbackModalHost over BeginPopupModal RuleNameDialog & EditHouseDialog
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    configureVerdanaFont(ImGui::GetIO(), 15.0f);

    UI::Dialogs::RuleNameDialog rule_dlg;
    rule_dlg.openSaveAs("KeepMeOpen");
    Services::UserFeedback::FeedbackService feedback;
    UI::FeedbackModalHost modal_host;

    auto step_rule = [&]() {
      TestHarness::runImGuiFrame([&]() {
        (void)rule_dlg.render();
        modal_host.render(feedback);
      });
    };
    step_rule();
    step_rule();
    require(rule_dlg.isOpen() &&
                findWindowContaining("###RuleNameDialog") != nullptr,
            "RuleNameDialog must open prior to FeedbackModalHost overlay");

    feedback.postAlert({
        .severity = Core::UserFeedback::Severity::Warning,
        .title = "Non-Eviction Over RuleName",
        .summary = "RuleNameDialog must remain intact underneath.",
        .source = "Test",
    });
    for (int i = 0; i < 3; ++i) {
      step_rule();
      require(modal_host.isModalOpen() && rule_dlg.isOpen() &&
                  findWindowContaining("###RuleNameDialog") != nullptr,
              "FeedbackModalHost must NOT evict open RuleNameDialog");
    }
    const auto alert1 = feedback.frontModal();
    require(alert1 != nullptr && feedback.resolveFrontAlert(alert1->id),
            "Resolving alert over RuleNameDialog failed");
    step_rule();
    step_rule();
    require(!modal_host.isModalOpen() && rule_dlg.isOpen(),
            "RuleNameDialog must remain open after FeedbackModalHost resolves");
    rule_dlg.reset();
    step_rule();

    Domain::ChunkedMap house_map;
    house_map.createNew(64, 64, 1098);
    auto h = std::make_unique<Domain::House>(1u);
    h->name = "Protected House";
    house_map.addHouse(std::move(h));
    Domain::History::HistoryManager history;

    UI::EditHouseDialog house_dlg;
    house_dlg.open(house_map, 1u);
    auto step_house = [&]() {
      TestHarness::runImGuiFrame([&]() {
        (void)house_dlg.render(&house_map, &history);
        modal_host.render(feedback);
      });
    };
    step_house();
    step_house();
    require(house_dlg.isOpen(),
            "EditHouseDialog must open prior to FeedbackModalHost overlay");

    feedback.postAlert({
        .severity = Core::UserFeedback::Severity::Warning,
        .title = "Non-Eviction Over EditHouse",
        .summary = "EditHouseDialog must remain intact underneath.",
        .source = "Test",
    });
    for (int i = 0; i < 3; ++i) {
      step_house();
      require(modal_host.isModalOpen() && house_dlg.isOpen(),
              "FeedbackModalHost must NOT evict open EditHouseDialog");
    }
    const auto alert2 = feedback.frontModal();
    require(alert2 != nullptr && feedback.resolveFrontAlert(alert2->id),
            "Resolving alert over EditHouseDialog failed");
    step_house();
    step_house();
    require(!modal_host.isModalOpen() && house_dlg.isOpen(),
            "EditHouseDialog must remain open after FeedbackModalHost resolves");
  }

  std::cout << "[PASS] Modal stacking over ExportMinimap / ClientConfig / Preferences+HotkeyEditor / RuleName / EditHouse\n";
}

void testMainWindowMapTabsAlwaysDockInCentralNodeAndFocusNewTab() {
  TestHarness::ScopedHeadlessImGui ctx(ImVec2(1600.0f, 900.0f));
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  // Poisoned imgui.ini matching the real user crash/float regression:
  // LeftSidebar occupies the left split (0x00000007), MapSession1 has
  // CentralNode DockId (0x00000013), while MapSession5..8 are saved floating
  // at (60,60) with no DockId (and MapSession8 is Collapsed=1).
  static constexpr const char *kPoisonedIni = R"(
[Window][LeftSidebar]
Pos=0,23
Size=350,850
Collapsed=0
DockId=0x00000007,0

[Window][MapSession1]
Pos=352,23
Size=1248,850
Collapsed=0
DockId=0x00000013,0

[Window][MapSession5]
Pos=60,60
Size=1016,527
Collapsed=0

[Window][MapSession8]
Pos=60,60
Size=1362,1101
Collapsed=1

[Docking][Data]
DockSpace       ID=0x08BD597D Window=0x1BBC0F80 Pos=0,23 Size=1600,850 Split=X
  DockNode      ID=0x00000007 Parent=0x08BD597D SizeRef=350,850 Selected=0x2F5A234D
  DockNode      ID=0x00000013 Parent=0x08BD597D SizeRef=1250,850 CentralNode=1 Selected=0xCEE4FA08
)";
  ImGui::LoadIniSettingsFromMemory(kPoisonedIni);

  Services::ViewSettings view_settings;
  Domain::SelectionSettings sel_settings;
  AppLogic::MapTabManager tabs;
  UI::MapPanel map_panel;
  UI::IngameBoxWindow ingame_box;
  Presentation::MenuBar menu_bar(view_settings, sel_settings, &map_panel, &tabs);
  Presentation::MainWindow main_window(view_settings, map_panel, ingame_box,
                                       menu_bar, &tabs);

  auto makeMap = [](const std::string &name) {
    auto m = std::make_unique<Domain::ChunkedMap>();
    m->createNew(64, 64, 1098);
    m->setName(name);
    return m;
  };

  auto stepFrames = [&](int count) {
    for (int f = 0; f < count; ++f) {
      TestHarness::runImGuiFrame([&]() {
        auto *active = tabs.getActiveSession();
        (void)main_window.renderEditor(active ? active->getMap() : nullptr,
                                       nullptr, nullptr, "Ready");
        if (ImGui::Begin("LeftSidebar")) {
          ImGui::TextUnformatted("Palette");
        }
        ImGui::End();
      });
      if (const auto pending = main_window.consumePendingActiveTab();
          pending.has_value()) {
        tabs.setActiveTab(*pending);
      }
    }
  };

  // Open maps 1..4 so next_session_id_ advances to 5, then close all tabs and
  // simulate the AppState::Startup gap (matching RenderOrchestrator.cpp:
  // neither MainWindow::renderEditor() nor docked editor sidebars render while
  // StartupDialog is shown).
  for (int i = 1; i <= 4; ++i) {
    tabs.openMap(makeMap("old_" + std::to_string(i)),
                 Utils::toUtf8Path("old_" + std::to_string(i) + ".otbm"));
  }
  stepFrames(3);
  (void)tabs.extractAllSessions();
  for (int f = 0; f < 2; ++f) {
    TestHarness::runImGuiFrame([&]() {
      if (ImGui::Begin("StartupDialog", nullptr, ImGuiWindowFlags_NoDocking)) {
        ImGui::TextUnformatted("Welcome");
      }
      ImGui::End();
    });
  }

  // Open MapSession5 ("qwe 8.0") after client switch -> must dock into the
  // central node (0x00000013), NEVER float at (60,60).
  tabs.openMap(makeMap("qwe 8.0"), Utils::toUtf8Path("qwe 8.0.otbm"));
  stepFrames(3);

  ImGuiWindow *win5 = findWindowContaining("###MapSession5");
  require(win5 != nullptr && win5->DockIsActive && win5->DockId != 0 &&
              !win5->Collapsed,
          "MapSession5 after client switch must be docked, uncollapsed, and active");
  const ImGuiID central_id = win5->DockId;
  require(central_id == 0x00000013U,
          std::format("MapSession5 must dock in CentralNode 0x00000013, got 0x{:08X}",
                      central_id));
  require(win5->Pos.x >= 300.0f,
          std::format("MapSession5 must dock right of LeftSidebar, got Pos=({:.1f},{:.1f})",
                      win5->Pos.x, win5->Pos.y));

  // Focus LeftSidebar, then open MapSession6 -> must still dock into CentralNode
  // (NOT LeftSidebar) and become active.
  TestHarness::runImGuiFrame([&]() {
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
    ImGui::SetWindowFocus("LeftSidebar");
  });
  tabs.openMap(makeMap("map_6"), Utils::toUtf8Path("map_6.otbm"));
  stepFrames(3);
  require(tabs.getActiveTabIndex() == 1,
          "Opening MapSession6 while LeftSidebar is focused must keep MapSession6 active");

  tabs.openMap(makeMap("map_7"), Utils::toUtf8Path("map_7.otbm"));
  stepFrames(3);
  tabs.openMap(makeMap("map_8"), Utils::toUtf8Path("map_8.otbm"));
  stepFrames(4);

  require(tabs.getActiveTabIndex() == 3,
          "Opening MapSession8 while MapSession7 is focused must NOT snap back active tab");

  for (int id : {5, 6, 7, 8}) {
    const std::string needle = "###MapSession" + std::to_string(id);
    ImGuiWindow *w = findWindowContaining(needle);
    require(w != nullptr && w->DockIsActive && w->DockId == central_id &&
                !w->Collapsed,
            "All MapSession tabs (" + needle +
                ") must stay docked in the shared central DockSpace tab bar and uncollapsed");
  }

  ImGuiWindow *win8 = findWindowContaining("###MapSession8");
  require(win8 != nullptr && win8->DockNode != nullptr &&
              win8->DockNode->VisibleWindow == win8,
          "Newly opened MapSession8 must be the selected visible tab in the central DockNode");

  // Programmatic tab switch while a modal popup is open and input is blocked
  // (e.g. CloseFlowCoordinator stepping across dirty tabs behind FeedbackModalHost)
  // must NOT close the modal popup, while still switching the visible map tab.
  main_window.setInputBlocked(true);
  bool guard_modal_open_before_switch = false;
  TestHarness::runImGuiFrame([&]() {
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
    ImGui::OpenPopup("GuardModal");
    if (ImGui::BeginPopupModal("GuardModal", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
      guard_modal_open_before_switch = true;
      ImGui::TextUnformatted("Unsaved changes");
      ImGui::EndPopup();
    }
  });
  require(guard_modal_open_before_switch,
          "GuardModal must open before programmatic tab switch");

  tabs.setActiveTab(0);
  main_window.requestFocusActiveTab();
  for (int f = 0; f < 3; ++f) {
    bool modal_rendered = false;
    TestHarness::runImGuiFrame([&]() {
      auto *active = tabs.getActiveSession();
      (void)main_window.renderEditor(active ? active->getMap() : nullptr,
                                     nullptr, nullptr, "Ready");
      if (ImGui::Begin("LeftSidebar")) {
        ImGui::TextUnformatted("Palette");
      }
      ImGui::End();
      if (ImGui::BeginPopupModal("GuardModal", nullptr,
                                 ImGuiWindowFlags_AlwaysAutoResize)) {
        modal_rendered = true;
        ImGui::TextUnformatted("Unsaved changes");
        if (f == 2) {
          ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
      }
    });
    require(modal_rendered,
            "Programmatic tab switch while blocked/modal-open must NOT close GuardModal");
  }
  main_window.setInputBlocked(false);
  require(win5->DockNode != nullptr && win5->DockNode->VisibleWindow == win5,
          "Programmatic tab switch behind modal must still select MapSession5 tab");

  // User manually focusing an earlier/other tab (MapSession8) must switch active
  // tab cleanly AND must NOT re-trigger SetNextWindowFocus() on Frame N+1
  // (tested popup-free so IsPopupOpen cannot mask a regression).
  TestHarness::runImGuiFrame([&]() {
    ImGui::SetWindowFocus(win8->Name);
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr,
                                   nullptr, nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
  });
  if (const auto pending = main_window.consumePendingActiveTab();
      pending.has_value()) {
    tabs.setActiveTab(*pending);
  }
  require(tabs.getActiveTabIndex() == 3,
          "User focusing MapSession8 tab must switch active tab to index 3");

  // Popup-free Frame N+1: focus LeftSidebar before renderEditor(); if
  // user_focused_session_id_ did not suppress SetNextWindowFocus(), win8 would
  // steal NavWindow back from LeftSidebar.
  TestHarness::runImGuiFrame([&]() {
    ImGui::SetWindowFocus("LeftSidebar");
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
  });
  require(ImGui::GetCurrentContext()->NavWindow != nullptr &&
              std::string_view(ImGui::GetCurrentContext()->NavWindow->Name) ==
                  "LeftSidebar",
          "User-initiated tab focus must NOT fire SetNextWindowFocus() on Frame N+1 and steal focus from LeftSidebar");

  // Dropped/unapplied consumePendingActiveTab() (e.g. close_flow frozen) must
  // NOT leave user_focused_session_id_ stale for a later programmatic switch.
  TestHarness::runImGuiFrame([&]() {
    ImGui::SetWindowFocus(win5->Name);
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
  });
  const auto dropped_pending = main_window.consumePendingActiveTab();
  require(dropped_pending.has_value() && *dropped_pending == 0,
          "Expected pending user focus on MapSession5 before simulating dropped apply");
  // Intentionally do NOT call tabs.setActiveTab(*dropped_pending); focus
  // LeftSidebar on next frame so std::exchange consumes the stale token.
  TestHarness::runImGuiFrame([&]() {
    ImGui::SetWindowFocus("LeftSidebar");
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
  });
  (void)main_window.consumePendingActiveTab();

  // Programmatic switch to tab 0 (WITHOUT requestFocusActiveTab) must still
  // focus win5 (proving user_focused_session_id_ did not go stale).
  tabs.setActiveTab(0);
  stepFrames(2);
  require(ImGui::GetCurrentContext()->NavWindow == win5 &&
              win5->DockNode != nullptr &&
              win5->DockNode->VisibleWindow == win5,
          "Programmatic switch to MapSession5 after an unapplied user focus must not be suppressed by a stale token");

  // Non-modal popup guard: open and render MenuPopup on Frame K so
  // g.OpenPopupStack holds a non-null popup.Window (with input_blocked=false),
  // then perform a programmatic tab switch to tab 3 on Frame K+1 and verify
  // MenuPopup survives AND the visible tab switches to MapSession8.
  bool popup_opened_frame_k = false;
  TestHarness::runImGuiFrame([&]() {
    auto *active = tabs.getActiveSession();
    (void)main_window.renderEditor(active ? active->getMap() : nullptr, nullptr,
                                   nullptr, "Ready");
    if (ImGui::Begin("LeftSidebar")) {
      ImGui::TextUnformatted("Palette");
    }
    ImGui::End();
    ImGui::OpenPopup("MenuPopup");
    if (ImGui::BeginPopup("MenuPopup")) {
      popup_opened_frame_k = true;
      ImGui::TextUnformatted("Menu item");
      ImGui::EndPopup();
    }
  });
  require(popup_opened_frame_k,
          "MenuPopup must open with a live popup window on Frame K");

  tabs.setActiveTab(3);
  for (int f = 0; f < 2; ++f) {
    bool menu_popup_survived = false;
    TestHarness::runImGuiFrame([&]() {
      auto *active = tabs.getActiveSession();
      (void)main_window.renderEditor(active ? active->getMap() : nullptr,
                                     nullptr, nullptr, "Ready");
      if (ImGui::Begin("LeftSidebar")) {
        ImGui::TextUnformatted("Palette");
      }
      ImGui::End();
      if (ImGui::BeginPopup("MenuPopup")) {
        menu_popup_survived = true;
        ImGui::TextUnformatted("Menu item");
        if (f == 1) {
          ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
      }
    });
    require(menu_popup_survived,
            "Programmatic tab switch with input_blocked=false must NOT close an already-open MenuPopup");
  }
  require(win8->DockNode != nullptr && win8->DockNode->VisibleWindow == win8,
          "Programmatic tab switch behind non-modal MenuPopup must still select MapSession8 tab");

  // Corrupted split imgui.ini lacking CentralNode=1 AND with MapSession1
  // poisoned to LeftSidebar's DockId (0x00000007): MainWindow must promote the
  // larger workspace leaf (0x00000013) to CentralNode and never lock maps in
  // LeftSidebar.
  {
    TestHarness::ScopedHeadlessImGui ctx2(ImVec2(1600.0f, 900.0f));
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    static constexpr const char *kNoCentralIni = R"(
[Window][LeftSidebar]
Pos=0,23
Size=350,850
Collapsed=0
DockId=0x00000007,0

[Window][MapSession1]
Pos=0,23
Size=350,850
Collapsed=0
DockId=0x00000007,0

[Docking][Data]
DockSpace       ID=0x08BD597D Window=0x1BBC0F80 Pos=0,23 Size=1600,850 Split=X
  DockNode      ID=0x00000007 Parent=0x08BD597D SizeRef=350,850 Selected=0x2F5A234D
  DockNode      ID=0x00000013 Parent=0x08BD597D SizeRef=1250,850 Selected=0xCEE4FA08
)";
    ImGui::LoadIniSettingsFromMemory(kNoCentralIni);

    Services::ViewSettings vs2;
    Domain::SelectionSettings ss2;
    AppLogic::MapTabManager tabs2;
    UI::MapPanel panel2;
    UI::IngameBoxWindow box2;
    Presentation::MenuBar bar2(vs2, ss2, &panel2, &tabs2);
    Presentation::MainWindow win_mgr2(vs2, panel2, box2, bar2, &tabs2);

    tabs2.openMap(makeMap("recovered_map"), Utils::toUtf8Path("recovered.otbm"));
    for (int f = 0; f < 4; ++f) {
      TestHarness::runImGuiFrame([&]() {
        auto *active = tabs2.getActiveSession();
        (void)win_mgr2.renderEditor(active ? active->getMap() : nullptr,
                                    nullptr, nullptr, "Ready");
        if (ImGui::Begin("LeftSidebar")) {
          ImGui::TextUnformatted("Palette");
        }
        ImGui::End();
      });
    }

    ImGuiWindow *map1 = findWindowContaining("###MapSession1");
    require(map1 != nullptr && map1->DockIsActive && map1->DockId == 0x00000013U,
            std::format("CentralNode-less split ini must dock MapSession1 into larger leaf 0x00000013, got 0x{:08X}",
                        map1 ? map1->DockId : 0U));
    require(map1->Pos.x >= 300.0f,
            std::format("MapSession1 must NOT be locked into LeftSidebar, got Pos=({:.1f},{:.1f})",
                        map1->Pos.x, map1->Pos.y));
  }

  std::cout << "[PASS] MainWindow always docks MapSession1..8 in central DockNode, preserves popups, and recovers CentralNode-less layouts\n";
}

} // namespace

TME_TEST_MAIN(ModalLayoutAndTooltipTests) {
  try {
    testMapCompatibilityPopupDynamicWidthAt15And20Pt();
    testClientConfigurationImportErrorTitle();
    testNewMapDialogSecTabDisablesCreateCta();
    testMenuBarDisabledReasonsAndClearRecent();
    testFilePanelTooltipsAndCloseShortcut();
    testResetAllHotkeysConfirmation();
    testModalStackingOverWorkDialogsAndPreferencesEscape();
    testMainWindowMapTabsAlwaysDockInCentralNodeAndFocusNewTab();
    std::cout << "ALL ModalLayoutAndTooltipTests PASSED (8 tests)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ModalLayoutAndTooltipTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
