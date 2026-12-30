#include "Tests/SystemFeedbackVisualCommon.h"
#include "Tests/PropertiesUiTestFixture.h"

#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/MapTabManager.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ThemeType.h"
#include "Presentation/StatusBar.h"
#include "Services/AppSettings.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/PreferencesDialog.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <chrono>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <string_view>
#include <utility>

namespace SystemFeedbackVisual {
namespace {

using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;

void captureScenario01StatusBarIdle(CaptureEnv &env) {
  FeedbackService feedback;
  Presentation::StatusBar status_bar;

  for (const auto &[theme, filename] :
       std::array<std::pair<ThemeType, std::string_view>, 2>{
           {{ThemeType::DocumentDark, "01_status_bar_idle.png"},
            {ThemeType::DocumentLight, "01_status_bar_idle_light.png"}}}) {
    env.imgui.applyTheme(theme, 1.0f);
    status_bar.reset();
    Presentation::StatusBarResult bar_res{};
    ImRect bar_rect{};
    ImRect dock_rect{};
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int) {
          Presentation::StatusBarContext ctx{};
          ctx.feedback = &feedback;
          ctx.baseline_text = "Ready | Client 15.25 (Canary)";
          renderMockEditorShell(ctx, status_bar, bar_res, bar_rect, dock_rect);
        });
    require(bar_res.rendered_height >= ImGui::GetFrameHeight(),
            "Scenario #01: StatusBar height must be >= FrameHeight");
    require(bar_rect.Min.y >= dock_rect.Max.y - 1.0f,
            "Scenario #01: StatusBar must be dock-safe with zero DockSpace overlap");
    env.save(filename, rgba);
  }
}

void captureScenario02StatusBarSuccessNotice(CaptureEnv &env) {
  FeedbackService feedback;
  feedback.postStatus({
      .severity = Severity::Success,
      .summary = "Saved world.otbm (142,310 tiles)",
      .source = "MapSave",
      .ttl = std::chrono::milliseconds{60000},
  });
  Presentation::StatusBar status_bar;

  for (const auto &[theme, filename] :
       std::array<std::pair<ThemeType, std::string_view>, 2>{
           {{ThemeType::DocumentDark, "02_status_bar_success_notice.png"},
            {ThemeType::DocumentLight,
             "02_status_bar_success_notice_light.png"}}}) {
    env.imgui.applyTheme(theme, 1.0f);
    status_bar.reset();
    Presentation::StatusBarResult bar_res{};
    ImRect bar_rect{};
    ImRect dock_rect{};
    std::string rendered_text;
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int frame) {
          if (frame == kWarmupFrames - 1) {
            ImGui::LogToBuffer(0);
          }
          Presentation::StatusBarContext ctx{};
          ctx.feedback = &feedback;
          ctx.baseline_text = "Ready | Client 15.25 (Canary)";
          renderMockEditorShell(ctx, status_bar, bar_res, bar_rect, dock_rect);
          if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
            rendered_text.assign(GImGui->LogBuffer.begin(),
                                 GImGui->LogBuffer.end());
            ImGui::LogFinish();
          }
        });
    require(bar_res.rendered_height >= ImGui::GetFrameHeight(),
            "Scenario #02: StatusBar height must be >= FrameHeight");
    require(bar_rect.Min.y >= dock_rect.Max.y - 1.0f,
            "Scenario #02: StatusBar must remain dock-safe");
    require(rendered_text.find("Saved world.otbm (142,310 tiles)") !=
                std::string::npos,
            "Scenario #02: StatusBar must render active success notice text");
    env.save(filename, rgba);
  }
}

void captureScenario03StatusBarSpriteStreaming(CaptureEnv &env) {
  FeedbackService feedback;
  const auto t0 = std::chrono::steady_clock::now();
  feedback.tick(t0);
  feedback.postStatus({
      .severity = Severity::Warning,
      .summary = "Missing monster: Shadow Stalker (placeholder created)",
      .source = "MapLoad",
      .ttl = std::chrono::milliseconds{100},
  });
  feedback.postStatus({
      .severity = Severity::Warning,
      .summary = "Normalized spawn radius 0 -> 1 at (32140, 31880, 7)",
      .source = "MapLoad",
      .ttl = std::chrono::milliseconds{100},
  });
  feedback.postStatus({
      .severity = Severity::Warning,
      .summary = "Duplicate zone id 14 ignored in world-zones.xml",
      .source = "MapLoad",
      .ttl = std::chrono::milliseconds{100},
  });
  feedback.tick(t0 + std::chrono::milliseconds{250});
  require(feedback.unreadWarningCount() == 3u,
          "Scenario #03: FeedbackService must report 3 unread warnings");

  struct Variant {
    ThemeType theme;
    float dpi;
    std::string_view filename;
  };
  constexpr std::array<Variant, 4> kVariants{{
      {ThemeType::DocumentDark, 1.0f, "03_status_bar_sprite_streaming.png"},
      {ThemeType::DocumentLight, 1.0f,
       "03_status_bar_sprite_streaming_light.png"},
      {ThemeType::DocumentDark, 1.5f, "03_status_bar_sprite_streaming_150.png"},
      {ThemeType::DocumentLight, 1.5f,
       "03_status_bar_sprite_streaming_light_150.png"},
  }};

  Presentation::StatusBar status_bar;
  for (const auto &v : kVariants) {
    env.imgui.applyTheme(v.theme, v.dpi);
    status_bar.reset();
    Presentation::StatusBarResult idle_res{};
    ImRect idle_bar_rect{};
    ImRect idle_dock_rect{};
    const auto idle_rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int) {
          Presentation::StatusBarContext ctx{};
          ctx.feedback = &feedback;
          ctx.baseline_text = "Ready | Client 15.25 (Canary)";
          ctx.pending_sprite_loads = 0u;
          ctx.now = t0 + std::chrono::milliseconds{500};
          renderMockEditorShell(ctx, status_bar, idle_res, idle_bar_rect,
                                idle_dock_rect);
        });
    require(!idle_res.sprite_streaming_pill_shown,
            "Scenario #03: Idle control frame must not show streaming pill");

    status_bar.reset();
    Presentation::StatusBarResult bar_res{};
    ImRect bar_rect{};
    ImRect dock_rect{};
    std::string rendered_text;
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int frame) {
          if (frame == kWarmupFrames - 1) {
            ImGui::LogToBuffer(0);
          }
          Presentation::StatusBarContext ctx{};
          ctx.feedback = &feedback;
          ctx.baseline_text = "Ready | Client 15.25 (Canary)";
          ctx.pending_sprite_loads = 428u;
          ctx.now = t0 + std::chrono::milliseconds{500};
          renderMockEditorShell(ctx, status_bar, bar_res, bar_rect, dock_rect);
          if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
            rendered_text.assign(GImGui->LogBuffer.begin(),
                                 GImGui->LogBuffer.end());
            ImGui::LogFinish();
          }
        });
    require(bar_res.sprite_streaming_pill_shown &&
                bar_res.rendered_height >= ImGui::GetFrameHeight(),
            "Scenario #03: Sprite streaming pill must render immediately for 428 pending sprites");
    require(rendered_text.find("3 warnings") != std::string::npos,
            "Scenario #03: StatusBar must render '3 warnings' unread badge");
    require(rgba != idle_rgba,
            "Scenario #03: Sprite streaming pill must visually paint pixels in the StatusBar");
    require(bar_rect.Min.y >= dock_rect.Max.y - 1.0f,
            "Scenario #03: StatusBar must remain dock-safe with zero DockSpace overlap");
    env.save(v.filename, rgba);
  }
}

void captureScenario07UnsavedSingleMap(CaptureEnv &env) {
  for (const auto &[theme, filename] :
       std::array<std::pair<ThemeType, std::string_view>, 2>{
           {{ThemeType::DocumentDark, "07_unsaved_single_map.png"},
            {ThemeType::DocumentLight, "07_unsaved_single_map_light.png"}}}) {
    env.imgui.applyTheme(theme, 1.0f);
    AppLogic::MapTabManager tabs;
    FeedbackService feedback;
    tabs.openMap(makeVisualMockMap("mapa;coração"),
                 Utils::toUtf8Path("mapa;coração.otbm"));
    tabs.getSession(0)->setModified(true);

    AppLogic::CloseFlowCoordinator flow({
        .tab_manager = &tabs,
        .feedback_sink = &feedback,
    });
    flow.requestCloseTab(tabs.getSession(0)->getID());

    UI::FeedbackModalHost host;
    ImRect modal_rect{};
    bool glyphs_verified = false;
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int) {
          host.render(feedback, nullptr);
          if (ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal()) {
            modal_rect = popup->Rect();
          }
          ImFont *font = ImGui::GetFont();
          const float body_size =
              UI::Typography::getSize(UI::Typography::Role::Body);
          ImFontBaked *baked = font ? font->GetFontBaked(body_size) : nullptr;
          if (baked &&
              baked->FindGlyphNoFallback(static_cast<ImWchar>(0x00E7u)) !=
                  nullptr &&
              baked->FindGlyphNoFallback(static_cast<ImWchar>(0x00E3u)) !=
                  nullptr &&
              baked->FindGlyphNoFallback(static_cast<ImWchar>(0x003Bu)) !=
                  nullptr) {
            glyphs_verified = true;
          }
        });
    require(host.isModalOpen() && modal_rect.GetWidth() > 300.0f,
            "Scenario #07: Unsaved single map modal must stay open");
    require(glyphs_verified,
            "Scenario #07: Verdana font must contain native glyphs for ç (U+00E7), ã (U+00E3), and ; (U+003B)");
    env.save(filename, rgba);

    feedback.cancelAllPendingModals();
    (void)env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target, 1,
        [&](int) { host.render(feedback, nullptr); });
  }
}

void captureScenario08UnsavedMultiMapSeq(CaptureEnv &env) {
  env.imgui.applyTheme(ThemeType::DocumentDark, 1.0f);
  AppLogic::MapTabManager tabs;
  FeedbackService feedback;
  tabs.openMap(makeVisualMockMap("thais"), Utils::toUtf8Path("thais.otbm"));
  tabs.openMap(makeVisualMockMap("carlin"), Utils::toUtf8Path("carlin.otbm"));
  tabs.openMap(makeVisualMockMap("venore"), Utils::toUtf8Path("venore.otbm"));
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.getSession(2)->setModified(true);

  AppLogic::CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .feedback_sink = &feedback,
  });
  flow.requestCloseAllMaps();

  UI::FeedbackModalHost host;
  ImRect modal_rect{};
  const auto rgba = env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
      kWarmupFrames, [&](int) {
        host.render(feedback, nullptr);
        if (ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal()) {
          modal_rect = popup->Rect();
        }
      });
  const auto front = feedback.frontModal();
  require(host.isModalOpen() && front != nullptr &&
              front->subtitle == "Map 1 of 3" && modal_rect.GetWidth() > 300.0f,
          "Scenario #08: Multi-map sequential prompt must display 'Map 1 of 3'");
  env.save("08_unsaved_multi_map_seq.png", rgba);

  // Verify real sequential progression to Map 2 of 3 on Don't Save
  require(feedback.resolveFrontChoice(1u, front->id),
          "Scenario #08: Resolving Map 1 of 3 (Don't Save) failed");
  (void)env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target, 1,
      [&](int) { host.render(feedback, nullptr); });
  const auto front2 = feedback.frontModal();
  require(host.isModalOpen() && front2 != nullptr &&
              front2->subtitle == "Map 2 of 3",
          "Scenario #08: Sequential multi-map close must advance to 'Map 2 of 3'");

  feedback.cancelAllPendingModals();
  (void)env.imgui.runWarmupFrames(
      env.gpu.device, env.gpu.staging, env.frame_ctx, env.target, 1,
      [&](int) { host.render(feedback, nullptr); });
}

void captureScenario12PreferencesSafetyStartup(CaptureEnv &env) {
  struct Variant {
    ThemeType theme;
    float dpi;
    std::string_view filename;
  };
  constexpr std::array<Variant, 4> kVariants{{
      {ThemeType::DocumentDark, 1.0f, "12_preferences_safety_startup.png"},
      {ThemeType::DocumentLight, 1.0f, "12_preferences_safety_startup_light.png"},
      {ThemeType::DocumentDark, 1.5f, "12_preferences_safety_startup_150.png"},
      {ThemeType::DocumentLight, 1.5f,
       "12_preferences_safety_startup_light_150.png"},
  }};

  for (const auto &v : kVariants) {
    env.imgui.applyTheme(v.theme, v.dpi);
    Services::AppSettings app_settings;
    app_settings.theme = v.theme;
    app_settings.editorCloseAction =
        Services::EditorCloseAction::ReturnToStartupMenu;
    app_settings.showLoadWarningsDialog = true;
    app_settings.alwaysMakeBackup = true;
    Services::ViewSettings view_settings;

    UI::PreferencesDialog prefs;
    prefs.setAppSettings(&app_settings);
    prefs.setViewSettings(&view_settings);
    prefs.setThemePtr(&app_settings.theme);
    prefs.show();

    ImRect modal_rect{};
    std::string rendered_text;
    const auto rgba = env.imgui.runWarmupFrames(
        env.gpu.device, env.gpu.staging, env.frame_ctx, env.target,
        kWarmupFrames, [&](int frame) {
          if (frame == kWarmupFrames - 1) {
            ImGui::LogToBuffer(0);
          }
          (void)prefs.render();
          if (frame == kWarmupFrames - 1 && GImGui && GImGui->LogEnabled) {
            rendered_text.assign(GImGui->LogBuffer.begin(),
                                 GImGui->LogBuffer.end());
            ImGui::LogFinish();
          }
          if (ImGuiWindow *win =
                  PropertiesUiTestSupport::findWindowContaining("###PreferencesDialog")) {
            modal_rect = win->Rect();
          }
        });
    require(prefs.isOpen() && modal_rect.GetWidth() >= 540.0f &&
                modal_rect.Max.x <= static_cast<float>(kShotWidth) + 1.0f &&
                modal_rect.Max.y <= static_cast<float>(kShotHeight) + 1.0f,
            "Scenario #12: PreferencesDialog must stay open within viewport");
    require(rendered_text.find("Startup") != std::string::npos &&
                rendered_text.find("Map Safety & Verification") !=
                    std::string::npos &&
                rendered_text.find("Return to Startup Menu (Default)") !=
                    std::string::npos &&
                rendered_text.find("Show load warnings in a dialog") !=
                    std::string::npos &&
                rendered_text.find("Always create timestamped map backups on save") !=
                    std::string::npos &&
                rendered_text.find("Close") != std::string::npos,
            "Scenario #12: PreferencesDialog must render Startup, Map Safety controls, and Close CTA");
    env.save(v.filename, rgba);
  }
}

} // namespace

void runCoreScenarios(CaptureEnv &env) {
  captureScenario01StatusBarIdle(env);
  captureScenario02StatusBarSuccessNotice(env);
  captureScenario03StatusBarSpriteStreaming(env);
  captureScenario07UnsavedSingleMap(env);
  captureScenario08UnsavedMultiMapSeq(env);
  captureScenario12PreferencesSafetyStartup(env);
}

} // namespace SystemFeedbackVisual
