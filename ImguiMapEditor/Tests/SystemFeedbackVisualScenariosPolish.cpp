#include "Tests/SystemFeedbackVisualCommon.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestTempDir.h"

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushSystem.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ThemeType.h"
#include "Domain/ClientVersion.h"
#include "Domain/Position.h"
#include "Domain/Search/FindItemFilter.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/StatusBar.h"
#include "Services/AppSettings.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/EditTownDialog.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/MapCompatibilityPopup.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/PreferencesDialog.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SystemFeedbackVisual {
namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;

void captureScenario21MapCompatPopupFixed(CaptureEnv &env) {
  auto runVariant = [&](ThemeType theme, float font_pt, float dpi,
                        bool intent_mismatch, std::string_view filename) {
    UI::Typography::setBaseSize(font_pt);
    env.imgui.applyTheme(theme, dpi);

    FeedbackService feedback;
    Presentation::StatusBar status_bar;
    UI::MapCompatibilityPopup popup;
    UI::MapCompatibilityResult compat{};
    compat.compatible = false;
    compat.intent_mismatch = intent_mismatch;
    compat.map_items_major = 4u;
    compat.map_items_minor = 4u;
    compat.client_version = 1098u;
    compat.client_items_major = 3u;
    compat.client_items_minor = 57u;
    compat.expected_spawn_mode = Domain::SpawnStorageMode::Unified;
    compat.incoming_spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    compat.expected_zone_system = std::string(Domain::ZoneSystems::kTfs);
    compat.incoming_zone_system = std::string(Domain::ZoneSystems::kCanary);
    popup.show(compat, Utils::toUtf8Path("world.otbm"));

    Presentation::StatusBarResult bar_res{};
    ImRect bar_rect{};
    ImRect dock_rect{};
    ImRect modal_rect{};
    float buttons_right_edge = 0.0f;
    float required_w = 0.0f;

    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int) {
          Presentation::StatusBarContext bar_ctx{};
          bar_ctx.feedback = &feedback;
          bar_ctx.baseline_text = "Ready | Client 10.98 (TFS)";
          renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect,
                                dock_rect);

          popup.render();
          if (ImGuiWindow *win = PropertiesUiTestSupport::findWindowContaining(
                  "Map Compatibility Warning")) {
            modal_rect = win->Rect();
            buttons_right_edge = win->DC.CursorMaxPos.x;
          }
          {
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
          }
        });

    require(popup.isOpen(),
            "Scenario #21: MapCompatibilityPopup must stay open");
    require(buttons_right_edge > modal_rect.Min.x + 100.0f,
            "Scenario #21: Could not measure footer buttons right edge");
    require(modal_rect.Max.x >= buttons_right_edge,
            std::format("Scenario #21 ({:.0f}pt, {:.1f}x): modal_rect.Max.x ({:.1f}) < "
                        "buttons_right_edge ({:.1f}) - button overflow!",
                        font_pt, dpi, modal_rect.Max.x, buttons_right_edge));
    require(modal_rect.GetWidth() >= std::max(540.0f, required_w) - 1.0f &&
                modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
                modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
            std::format("Scenario #21 ({:.0f}pt, {:.1f}x): invalid modal bounds "
                        "({:.1f}x{:.1f}, req={:.1f})",
                        font_pt, dpi, modal_rect.GetWidth(),
                        modal_rect.GetHeight(), required_w));
    if (!filename.empty()) {
      env.save(filename, rgba);
    }
  };

    struct Variant {
      ThemeType theme;
      float font_pt;
      float dpi;
      std::string_view filename;
    };
    constexpr std::array<Variant, 4> kCapturedVariants{{
        {ThemeType::DocumentDark, 15.0f, 1.0f, "21_map_compat_popup_fixed.png"},
        {ThemeType::DocumentLight, 15.0f, 1.0f, "21_map_compat_popup_fixed_light.png"},
        {ThemeType::DocumentDark, 15.0f, 1.5f, "21_map_compat_popup_fixed_150.png"},
        {ThemeType::DocumentLight, 15.0f, 1.5f, "21_map_compat_popup_fixed_light_150.png"},
    }};

    for (const auto &v : kCapturedVariants) {
      runVariant(v.theme, v.font_pt, v.dpi, /*intent_mismatch=*/false, v.filename);
    }
    // Verify 20 pt typography (3-button version mismatch & 2-button intent mismatch).
    runVariant(ThemeType::DocumentDark, 20.0f, 1.0f, /*intent_mismatch=*/false, {});
    runVariant(ThemeType::DocumentDark, 20.0f, 1.0f, /*intent_mismatch=*/true, {});

    UI::Typography::setBaseSize(UI::Typography::DEFAULT_BASE_SIZE);
    env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);
}

void captureScenario22ClientConfigImportError(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);

  TestSupport::IsolatedStorageEnv iso("tme_visual_client_cfg_import_err");
  const fs::path bad_toml = iso.tmp.path / "broken_profile.toml";
  {
    std::ofstream out(bad_toml, std::ios::binary | std::ios::trunc);
    out << "name = [invalid toml syntax\n";
  }

  Services::ClientVersionRegistry registry(iso.storage_paths);
  Domain::ClientVersion cv(1u, 1525u, "Tibia 15.25 (Canary)", 4u);
  cv.setDataSource(Domain::ItemDataSource::Protobuf);
  cv.setClientPath(iso.tmp.path);
  require(registry.addClient(cv), "Scenario #22: addClient failed");

  Presentation::ClientConfigurationController ctrl;
  ctrl.init(&registry, nullptr, nullptr);
  ctrl.open(1u);

  TestSupport::MockFileDialogService fake_dialog;
  fake_dialog.setNextOpenPath(bad_toml);
  UI::ClientConfigurationDialog dialog;
  dialog.setFileDialogService(&fake_dialog);

  FeedbackService feedback;
  Presentation::StatusBar status_bar;
  Presentation::StatusBarResult bar_res{};
  ImRect bar_rect{};
  ImRect dock_rect{};
  ImRect modal_rect{};
  std::vector<uint8_t> last_rgba;

  auto step = [&]() {
    env.imgui.beginFrame(env.gpu.device, env.gpu.staging, env.frame_ctx,
                         env.target);
    Presentation::StatusBarContext bar_ctx{};
    bar_ctx.feedback = &feedback;
    bar_ctx.baseline_text = "Ready | Client 15.25 (Canary)";
    renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect, dock_rect);

    dialog.render(ctrl);
    if (ImGuiWindow *err_win =
            PropertiesUiTestSupport::findWindowContaining("###ValidationErrorModal");
        err_win && err_win->Active) {
      modal_rect = err_win->Rect();
    }
    last_rgba = env.imgui.endAndReadTopDown(env.gpu.device, env.gpu.staging,
                                            env.frame_ctx, env.target);
    fake_dialog.drainMainThreadCallbacks();
  };

  step();
  step();
  ImGuiWindow *list_win = PropertiesUiTestSupport::findWindowByLeaf("##client_list_pane");
  require(list_win != nullptr, "Scenario #22: ##client_list_pane must exist");
  PropertiesUiTestSupport::activateItem(
      list_win, list_win->GetID(ICON_FA_FILE_IMPORT "##import_client"), step);
  for (int i = 0; i < kWarmupFrames; ++i) step();

  require(ctrl.validationErrorContext() ==
              Services::ClientConfig::ClientConfigErrorContext::Import,
          "Scenario #22: Failed TOML import must set Import context");
  ImGuiWindow *err_win =
      PropertiesUiTestSupport::findWindowContaining("###ValidationErrorModal");
  require(err_win != nullptr && err_win->Active,
          "Scenario #22: Import validation error window must be open and active");
  const std::string_view title(err_win->Name);
  require(title.find("Cannot Import Configuration") != std::string_view::npos &&
              title.find("Cannot Save Configuration") == std::string_view::npos,
          "Scenario #22: Modal title must be 'Cannot Import Configuration'");
  require(modal_rect.GetWidth() >= 360.0f &&
              modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
          "Scenario #22: Import error modal must fit inside viewport");
  env.save("22_client_config_import_error.png", last_rgba);
  PropertiesUiTestSupport::pressKey(step, ImGuiKey_Escape);
  ctrl.close();
  step();
}

void captureScenario24ConfirmResetHotkeys(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);

  Services::AppSettings app_settings;
  app_settings.theme = ThemeType::DocumentDark;
  Services::ViewSettings view_settings;
  Services::HotkeyRegistry hotkey_reg = Services::HotkeyRegistry::createDefaults();
  FeedbackService feedback;
  Presentation::StatusBar status_bar;

  UI::PreferencesDialog prefs;
  prefs.setAppSettings(&app_settings);
  prefs.setViewSettings(&view_settings);
  prefs.setThemePtr(&app_settings.theme);
  prefs.setHotkeyRegistry(&hotkey_reg);
  prefs.setFeedbackSink(&feedback);
  prefs.show();

  UI::FeedbackModalHost modal_host;
  Presentation::StatusBarResult bar_res{};
  ImRect bar_rect{};
  ImRect dock_rect{};
  ImRect modal_rect{};
  std::vector<uint8_t> last_rgba;

  auto step = [&]() {
    env.imgui.beginFrame(env.gpu.device, env.gpu.staging, env.frame_ctx,
                         env.target);
    Presentation::StatusBarContext bar_ctx{};
    bar_ctx.feedback = &feedback;
    bar_ctx.baseline_text = "Ready | Client 15.25 (Canary)";
    renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect, dock_rect);

    (void)prefs.render();
    modal_host.render(feedback, nullptr);
    if (ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal()) {
      modal_rect = popup->Rect();
    }
    last_rgba = env.imgui.endAndReadTopDown(env.gpu.device, env.gpu.staging,
                                            env.frame_ctx, env.target);
  };

  step();
  step();

  ImGuiWindow *prefs_win = PropertiesUiTestSupport::findWindowContaining("###PreferencesDialog");
  require(prefs_win != nullptr, "Scenario #24: PreferencesDialog must exist");
  const ImGuiID hotkeys_tab_id = PropertiesUiTestSupport::findTabItemId(prefs_win, 1);
  require(hotkeys_tab_id != 0, "Scenario #24: Hotkeys tab must exist");
  PropertiesUiTestSupport::activateItem(prefs_win, hotkeys_tab_id, step);

  ImGuiWindow *hotkeys_body = PropertiesUiTestSupport::findWindowByLeaf("##PrefsHotkeysBody");
  require(hotkeys_body != nullptr, "Scenario #24: ##PrefsHotkeysBody must exist");
  PropertiesUiTestSupport::activateItem(
      hotkeys_body, hotkeys_body->GetID(ICON_FA_ROTATE_LEFT " Reset All to Defaults"), step);
  for (int i = 0; i < kWarmupFrames; ++i) step();

  const auto front = feedback.frontModal();
  require(modal_host.isModalOpen() && front != nullptr &&
              front->title == "Reset All Hotkeys" &&
              front->options.size() == 2u &&
              front->options[0].label == "Reset All" &&
              front->options[0].emphasis == ButtonEmphasis::DestructiveAccent &&
              front->options[1].label == "Cancel" &&
              front->options[1].emphasis == ButtonEmphasis::SubtleDismiss,
          "Scenario #24: Reset All Hotkeys modal must show destructive [Reset All] [Cancel]");
  require(modal_rect.GetWidth() >= 340.0f &&
              modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
          "Scenario #24: Reset All Hotkeys modal must fit cleanly inside viewport");
  env.save("24_confirm_reset_hotkeys.png", last_rgba);
  feedback.cancelAllPendingModals();
  step();
}

void captureScenario26DisabledTooltipHover(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);

  FeedbackService feedback;
  Presentation::StatusBar status_bar;
  UI::Dialogs::FindItemDialog find_dialog;
  find_dialog.open(Domain::Search::FindItemOpenOptions{
      .window_title = "Search for Item",
      .action_set = Domain::Search::FindItemActionSet::SearchAndSelect,
      .default_action = Domain::Search::FindItemDefaultAction::SearchMap,
      .search_scope = Domain::Search::SearchScope::Map,
      .include_creatures = true,
  });

  Presentation::StatusBarResult bar_res{};
  ImRect bar_rect{};
  ImRect dock_rect{};
  ImRect dlg_rect{};
  bool tooltip_visible = false;
  std::string last_rendered_text;
  std::vector<uint8_t> last_rgba;

  auto step = [&](float dt_override, bool capture_text = false) {
    env.imgui.beginFrame(env.gpu.device, env.gpu.staging, env.frame_ctx,
                         env.target, dt_override);
    if (capture_text) {
      ImGui::LogToBuffer(0);
    }
    Presentation::StatusBarContext bar_ctx{};
    bar_ctx.feedback = &feedback;
    bar_ctx.baseline_text = "Ready | Client 15.25 (Canary)";
    renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect, dock_rect);

    (void)find_dialog.render(UI::Dialogs::FindItemDialogRenderContext{});
    if (capture_text && GImGui && GImGui->LogEnabled) {
      last_rendered_text.assign(GImGui->LogBuffer.begin(),
                                GImGui->LogBuffer.end());
      ImGui::LogFinish();
    }
    if (ImGuiWindow *w =
            PropertiesUiTestSupport::findWindowContaining("###FindItemDialog")) {
      dlg_rect = w->Rect();
    }
    tooltip_visible = PropertiesUiTestSupport::isTooltipActiveThisFrame();
    last_rgba = env.imgui.endAndReadTopDown(env.gpu.device, env.gpu.staging,
                                            env.frame_ctx, env.target);
  };

  step(0.016f);
  step(0.016f);

  ImGuiWindow *dlg_win =
      PropertiesUiTestSupport::findWindowContaining("###FindItemDialog");
  require(dlg_win != nullptr,
          "Scenario #26: FindItemDialog window must exist");

  // Compute exact center of the disabled "Search Map" button (index 1 of 4
  // right-aligned Pattern A buttons in FindItemDialog::renderFooter).
  const ImGuiStyle &style = ImGui::GetStyle();
  const float btn_w = UI::Utils::computeClusterButtonWidth(
      {"Search Filtered", "Search Map", "Select Item", "Cancel"}, 100.0f,
      16.0f);
  const float sp = style.ItemSpacing.x;
  const float right_edge = dlg_win->Pos.x + dlg_win->Size.x - style.WindowPadding.x;
  const float search_map_x = right_edge - (btn_w * 2.5f + sp * 2.0f);
  const float footer_y =
      dlg_win->Pos.y + dlg_win->Size.y - style.WindowPadding.y -
      ImGui::GetFrameHeight() * 0.5f;

  // Move pointer across two frames to clear NavCursorVisible and anchor tooltip
  // to the hovered disabled "Search Map" CTA.
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(search_map_x - 8.0f, footer_y);
  step(0.016f);
  io.AddMousePosEvent(search_map_x, footer_y);

  const float target_delay = std::max(0.45f, style.HoverDelayNormal + 0.10f);
  float elapsed_dt = 0.0f;
  ImRect tooltip_rect{};
  for (int i = 0; i < 12; ++i) {
    constexpr float kStepDt = 0.10f;
    step(kStepDt, true);
    elapsed_dt += kStepDt;
    if (ImGuiWindow *tip = ImGui::FindWindowByName("##Tooltip_00"); tip && tip->Active) {
      tooltip_rect = tip->Rect();
    }
    if (tooltip_visible && elapsed_dt >= target_delay) break;
  }

  require(tooltip_visible && elapsed_dt >= style.HoverDelayNormal,
          "Scenario #26: Synthetic hover on disabled FindItemDialog CTA must activate tooltip");
  require(last_rendered_text.find("Select") != std::string::npos ||
              last_rendered_text.find("Enter") != std::string::npos ||
              last_rendered_text.find("filter") != std::string::npos,
          "Scenario #26: Disabled tooltip must render descriptive reason text");
  require(tooltip_rect.Min.x >= dlg_rect.Min.x + dlg_rect.GetWidth() * 0.40f &&
              tooltip_rect.Min.y >= dlg_rect.Min.y + dlg_rect.GetHeight() * 0.70f,
          "Scenario #26: Disabled tooltip must anchor beside the hovered footer button");
  require(dlg_rect.GetWidth() >= 540.0f && dlg_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f,
          "Scenario #26: FindItemDialog must fit cleanly within viewport");
  env.save("26_disabled_tooltip_hover.png", last_rgba);

  io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
  step(0.016f);
}

void captureScenario27PickModeBannerTown(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);
  auto map = makeVisualMockMap("forgotten_realms.otbm");
  map->addTown(1u, "Thais", Domain::Position{32369, 32241, 7});

  Brushes::BrushSystem brush_system;
  AppLogic::CanvasModeCoordinator mode_coord(brush_system.getController());
  UI::EditTownDialog edit_town;
  edit_town.openEdit(*map, 1u);
  edit_town.startPickFromMap(&brush_system.getController(), &mode_coord);
  require(edit_town.isPicking(), "Scenario #27: EditTownDialog must enter temple pick mode");

  FeedbackService feedback;
  Presentation::StatusBar status_bar;
  Presentation::StatusBarResult bar_res{};
  ImRect bar_rect{}, dock_rect{}, banner_rect{};
  std::string banner_text;

  const auto rgba = env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
      kWarmupFrames, [&](int frame) {
        if (frame == kWarmupFrames - 1) {
          ImGui::LogToBuffer(0);
        }
        Presentation::StatusBarContext bar_ctx{};
        bar_ctx.feedback = &feedback;
        bar_ctx.baseline_text = "Ready | Client 15.25 (Canary)";
        renderMockEditorShell(bar_ctx, status_bar, bar_res, bar_rect, dock_rect);
        (void)edit_town.render(map.get(), nullptr, &brush_system.getController(), &mode_coord);
        if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
          banner_text.assign(GImGui->LogBuffer.begin(), GImGui->LogBuffer.end());
          ImGui::LogFinish();
        }
        if (ImGuiWindow *w = ImGui::FindWindowByName("##TownTemplePickBanner")) banner_rect = w->Rect();
      });

  require(edit_town.isPicking() && banner_rect.GetWidth() >= 320.0f &&
              banner_rect.Min.x >= 0.0f && banner_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
              banner_rect.Min.y >= 0.0f && banner_rect.Max.y < 120.0f,
          "Scenario #27: Shared PickModeBanner must render top-centered within viewport");
  require(banner_text.find("Esc") != std::string::npos &&
              banner_text.find("Cancel") != std::string::npos,
          "Scenario #27: Shared PickModeBanner must render instruction text and Esc/Cancel hint");
  env.save("27_pick_mode_banner_town.png", rgba);
}

} // namespace

void runPolishScenarios(CaptureEnv &env) {
  captureScenario21MapCompatPopupFixed(env);
  captureScenario22ClientConfigImportError(env);
  captureScenario24ConfirmResetHotkeys(env);
  captureScenario26DisabledTooltipHover(env);
  captureScenario27PickModeBannerTown(env);
}

} // namespace SystemFeedbackVisual
