#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ScopedOwnerToken.h"
#include "Presentation/StatusBar.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Feedback/LoadWarningsLog.h"
#include "Services/StoragePaths.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/ProgressModal.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;
using namespace std::chrono_literals;

void testScopedOwnerToken() {
  Core::ScopedOwnerToken empty_tok;
  require(!empty_tok.isAlive(),
          "Default-constructed ScopedOwnerToken must be dead");

  Core::ScopedOwnerToken dangling_tok;
  {
    Core::ScopedOwner owner;
    const auto tok1 = owner.token();
    require(tok1.isAlive(), "Fresh owner token must be alive");
    owner.cancelPending();
    require(!tok1.isAlive(),
            "cancelPending must invalidate old token while owner lives");
    dangling_tok = owner.token();
    require(dangling_tok.isAlive(), "New token after cancelPending must be alive");
  }
  require(!dangling_tok.isAlive(),
          "Destroying ScopedOwner must invalidate issued tokens");
}

void testStatusLastWriteWinsAndTtl() {
  FeedbackService svc;
  const auto t0 = std::chrono::steady_clock::time_point{10'000ms};
  svc.tick(t0);

  uint64_t seen_ver = 0u;
  std::optional<ActiveStatusBanner> cached;
  require(svc.syncStatusSnapshot(seen_ver, cached) && !cached.has_value(),
          "Initial sync should report empty banner");
  require(!svc.syncStatusSnapshot(seen_ver, cached),
          "Unchanged syncStatusSnapshot must return false");

  svc.postStatus({.severity = Severity::Info,
                  .summary = "Loaded map",
                  .source = "MapLoad"});
  require(svc.syncStatusSnapshot(seen_ver, cached) && cached.has_value() &&
              cached->summary == "Loaded map",
          "Info status must become active");

  // Default TTL is 5000ms
  svc.tick(t0 + 4999ms);
  require(svc.activeStatus().has_value(), "Banner must remain active before 5s TTL");
  svc.tick(t0 + 5000ms);
  require(!svc.activeStatus().has_value(), "Banner must expire at 5s TTL");

  // Last-write-wins: newer status always replaces current regardless of severity
  const auto t1 = t0 + 10'000ms;
  svc.tick(t1);
  svc.postStatus({.severity = Severity::Error,
                  .summary = "Save failed",
                  .source = "MapSave",
                  .ttl = 2000ms});
  require(svc.activeStatus().has_value() &&
              svc.activeStatus()->severity == Severity::Error &&
              svc.activeStatus()->summary == "Save failed",
          "Error status must become active");

  svc.postStatus({.severity = Severity::Info,
                  .summary = "Recovered",
                  .source = "App",
                  .ttl = 1500ms});
  require(svc.activeStatus().has_value() &&
              svc.activeStatus()->severity == Severity::Info &&
              svc.activeStatus()->summary == "Recovered",
          "Newer status must replace previous status (last-write-wins)");

  svc.tick(t1 + 1499ms);
  require(svc.activeStatus().has_value(), "Explicit TTL must be honored");
  svc.tick(t1 + 1500ms);
  require(!svc.activeStatus().has_value(), "Explicit TTL must expire");

  // Empty summary is ignored; clearStatus clears immediately
  svc.postStatus({.severity = Severity::Warning,
                  .summary = "Transient warning",
                  .source = "Test"});
  svc.postStatus({.severity = Severity::Info, .summary = "", .source = "Empty"});
  require(svc.activeStatus().has_value() &&
              svc.activeStatus()->summary == "Transient warning",
          "Empty summary status must be ignored");
  svc.clearStatus();
  require(!svc.activeStatus().has_value(), "clearStatus must clear banner");
}

void testModalPriorityChainingOwnershipAndCancellation() {
  FeedbackService svc;

  // 1. Priority ordering & ModalPriority::Front FIFO preservation
  svc.postAlert({.title = "Normal1", .summary = "First normal"});
  svc.postAlert({.priority = ModalPriority::Front,
                 .title = "Front1",
                 .summary = "First urgent front"});
  svc.postAlert({.priority = ModalPriority::Front,
                 .title = "Front2",
                 .summary = "Second urgent front"});
  auto snap1 = svc.frontModal();
  require(snap1 && snap1->title == "Front1",
          "Multiple Front modals queued before display must preserve FIFO (Front1 first)");

  svc.postAlert({.priority = ModalPriority::Front,
                 .title = "Front3",
                 .summary = "Third urgent front"});
  auto still_front1 = svc.frontModal();
  require(still_front1 && still_front1->id == snap1->id,
          "Active front modal must remain stable until resolved");
  require(svc.resolveFrontAlert(snap1->id), "resolveFrontAlert must pop Front1");

  require(snap1->title == "Front1", "Popped ModalSnapshot must stay valid");
  auto snap2 = svc.frontModal();
  require(snap2 && snap2->title == "Front2",
          "Front2 must surface second in Front FIFO order");
  require(svc.resolveFrontAlert(snap2->id), "resolveFrontAlert Front2");
  auto snap3 = svc.frontModal();
  require(snap3 && snap3->title == "Front3",
          "Front3 must surface third ahead of Normal1");
  require(svc.resolveFrontAlert(snap3->id), "resolveFrontAlert Front3");
  auto snap_n1 = svc.frontModal();
  require(snap_n1 && snap_n1->title == "Normal1", "Normal1 must appear last");
  require(svc.resolveFrontAlert(snap_n1->id), "resolveFrontAlert Normal1");

  // 2. Re-entrant Choice chaining (no mutex deadlock) with ModalPriority::Front
  svc.postAlert({.title = "QueuedNormal", .summary = "Waiting behind chain"});
  std::vector<std::string> events;
  svc.requestChoice({
      .priority = ModalPriority::Front,
      .title = "Close Map 1",
      .message = "Save map 1?",
      .options =
          {
              {.label = "Save",
               .emphasis = ButtonEmphasis::PrimaryAccent,
               .on_selected =
                   [&]() {
                     events.push_back("map1_saved");
                     svc.requestChoice({
                         .priority = ModalPriority::Front,
                         .title = "Close Map 2",
                         .message = "Save map 2?",
                         .options =
                             {{.label = "Discard",
                               .emphasis = ButtonEmphasis::DestructiveAccent,
                               .on_selected =
                                   [&]() { events.push_back("map2_discarded"); }}},
                         .on_escape = [&]() { events.push_back("map2_escaped"); },
                     });
                   }},
          },
      .on_escape = [&]() { events.push_back("map1_escaped"); },
  });

  auto c1 = svc.frontModal();
  require(c1 && c1->title == "Close Map 1", "Close Map 1 must be front");
  require(svc.resolveFrontChoice(0u, c1->id), "resolveFrontChoice 0 failed");
  require(events.size() == 1u && events[0] == "map1_saved",
          "Choice 1 callback did not execute");
  auto c2 = svc.frontModal();
  require(c2 && c2->title == "Close Map 2",
          "Re-entrant Front choice must chain ahead of QueuedNormal");
  require(svc.escapeFrontModal(c2->id), "escapeFrontModal on Close Map 2 failed");
  require(events.size() == 2u && events[1] == "map2_escaped",
          "on_escape callback did not execute");
  auto qn = svc.frontModal();
  require(qn && qn->title == "QueuedNormal", "QueuedNormal resumes after chain");
  require(svc.resolveFrontAlert(qn->id), "resolve QueuedNormal");

  // 3. ScopedOwnerToken expiration
  bool expired_fired = false;
  {
    Core::ScopedOwner owner;
    const auto dead_tok = owner.token();
    owner.cancelPending();
    svc.requestChoice({
        .title = "AlreadyExpired",
        .message = "Dropped immediately",
        .options = {{.label = "Go", .on_selected = [&]() { expired_fired = true; }}},
        .owner_token = dead_tok,
    });
    require(!svc.hasPendingModals(),
            "Already-expired owner_token choice must be dropped on enqueue");
  }
  {
    Core::ScopedOwner owner;
    svc.requestChoice({
        .title = "ExpiresInQueue",
        .message = "Will expire before frontModal",
        .options = {{.label = "Go", .on_selected = [&]() { expired_fired = true; }}},
        .owner_token = owner.token(),
    });
    owner.cancelPending();
    require(svc.frontModal() == nullptr && !svc.hasPendingModals(),
            "Expired queued modal must be pruned by frontModal");
  }
  {
    Core::ScopedOwner owner;
    svc.requestChoice({
        .title = "ExpiresBeforeResolve",
        .message = "Will expire after frontModal before resolve",
        .options = {{.label = "Go", .on_selected = [&]() { expired_fired = true; }}},
        .owner_token = owner.token(),
    });
    auto snap = svc.frontModal();
    require(snap != nullptr, "Modal should be visible before cancel");
    owner.cancelPending();
    require(!svc.resolveFrontChoice(0u, snap->id),
            "resolveFrontChoice must refuse callback once owner_token expired");
  }
  require(!expired_fired, "Expired owner callbacks must never fire");

  // 4. cancelForSession & cancelAllPendingModals
  bool cancelled_fired = false;
  svc.postAlert({.title = "Sess1Alert", .summary = "s1", .scope_session_id = 10u});
  svc.requestChoice({.title = "Sess1Choice",
                     .message = "s1",
                     .options = {{.label = "OK", .on_selected = [&]() { cancelled_fired = true; }}},
                     .scope_session_id = 10u});
  svc.postAlert({.title = "Sess2Alert", .summary = "s2", .scope_session_id = 20u});
  svc.postAlert({.title = "AppAlert", .summary = "app"});
  svc.cancelForSession(10u);
  require(svc.pendingModalCount() == 2u, "cancelForSession must drop only matching session");
  auto s2 = svc.frontModal();
  require(s2 && s2->title == "Sess2Alert", "Non-matching session modal must remain");
  svc.cancelAllPendingModals();
  require(!svc.hasPendingModals() && svc.frontModal() == nullptr && !cancelled_fired,
          "cancelAllPendingModals drops all modals without firing callbacks");

  // 5. postWarnings always pushes Warnings modal (Redux parity)
  svc.postWarnings({.title = "Map Loader Warnings",
                    .warnings = {"Missing creature: Rat", "Unknown tile flag"},
                    .source = "MapLoad"});
  auto w1 = svc.frontModal();
  require(w1 && w1->kind == ModalKind::Warnings && w1->details.size() == 2u,
          "postWarnings must always push Warnings modal");
  require(svc.resolveFrontWarnings(w1->id) && !svc.hasPendingModals(),
          "resolveFrontWarnings must pop Warnings modal");

  // 6. Concurrent producer safety
  constexpr int kThreads = 4, kPerThread = 25;
  {
    std::vector<std::jthread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
      workers.emplace_back([&, t]() {
        for (int i = 0; i < kPerThread; ++i) {
          svc.postStatus({.severity = Severity::Info,
                          .summary = "T" + std::to_string(t) + "_" + std::to_string(i),
                          .source = "MT"});
          svc.postAlert({.title = "MTAlert", .summary = "Worker alert"});
        }
      });
    }
  }
  size_t resolved = 0u;
  while (auto m = svc.frontModal()) {
    require(svc.resolveFrontAlert(m->id), "resolve MT alert");
    ++resolved;
  }
  require(resolved == static_cast<size_t>(kThreads * kPerThread),
          "All concurrent alerts must resolve");
}

void testHeadlessImGuiComponents() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |=
      ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;

  // 1. UI::Utils::renderInlineNotice across themes & action button click
  for (const ThemeType theme : {ThemeType::DocumentDark, ThemeType::DocumentLight}) {
    ApplyTheme(theme);
    bool action_clicked = false;
    auto stepNotice = [&]() {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 200.0f), ImGuiCond_Always);
        ImGui::Begin("##NoticeHost");
        action_clicked |= UI::Utils::renderInlineNotice(
            Severity::Warning, "Overwrite existing tiles will replace map contents.",
            "Destructive Import Mode", "Dismiss", "Dismiss this notice");
        ImGui::End();
      });
    };
    stepNotice();
    ImGuiWindow *win = findWindowContaining("##NoticeHost");
    require(win != nullptr, "##NoticeHost must exist");
    activateItem(win, win->GetID("Dismiss"), stepNotice);
    require(action_clicked, "Clicking renderInlineNotice action must fire");
  }

  // 2. FeedbackModalHost: Alert ([Copy Details] + [OK])
  FeedbackService svc;
  UI::FeedbackModalHost host;
  svc.postAlert({.severity = Severity::Error,
                 .title = "Failed to Save Map",
                 .summary = "Access denied writing world.otbm.",
                 .details = {"Win32 error 5: Access is denied."},
                 .source = "MapSave"});
  auto stepHost = [&]() { runImGuiFrame([&]() { host.render(svc); }); };
  stepHost();
  stepHost();
  ImGuiWindow *alert_popup = activePopupWindow();
  require(alert_popup != nullptr && host.isModalOpen(), "Alert popup must open");
  require(std::string_view(alert_popup->Name).find("###FeedbackAlertModal") !=
              std::string_view::npos,
          "Alert modal must use fixed ###FeedbackAlertModal ID");
  ImGui::ClosePopupToLevel(0, false);
  stepHost();
  stepHost();
  alert_popup = activePopupWindow();
  require(alert_popup != nullptr && host.isModalOpen(),
          "FeedbackModalHost must self-heal if evicted from OpenPopupStack");
  activateItem(alert_popup, alert_popup->GetID(ICON_FA_COPY " Copy Details"), stepHost);
  require(imgui.clipboard.find("Access is denied.") != std::string::npos && host.isModalOpen(),
          "Copy Details must populate clipboard and keep alert open");
  ImGui::FocusWindow(alert_popup);
  ImGui::SetFocusID(alert_popup->GetID(ICON_FA_COPY " Copy Details"), alert_popup);
  GImGui->NavCursorVisible = true;
  pressKey(stepHost, ImGuiKey_Enter);
  require(host.isModalOpen() && svc.hasPendingModals(),
          "Enter while Copy Details is focused must not dismiss Alert");
  GImGui->NavId = 0;
  GImGui->NavCursorVisible = false;
  pressKey(stepHost, ImGuiKey_Enter);
  require(!host.isModalOpen() && !svc.hasPendingModals(), "Enter resolves Alert");

  // 2b. ProgressModal self-healing eviction guard
  {
    UI::ProgressModal prog;
    Core::UserFeedback::ProgressSnapshot ps{};
    ps.title = "Saving Map";
    ps.stage = "Writing tiles...";
    ps.determinate = true;
    ps.fraction = 0.5f;
    UI::ProgressModal::RenderResult pr{};
    auto stepProg = [&](bool show) {
      runImGuiFrame([&]() { pr = prog.render(ps, show); });
    };
    stepProg(true);
    stepProg(true);
    require(pr.is_open && activePopupWindow() != nullptr,
            "ProgressModal must open on popup stack");
    ImGui::ClosePopupToLevel(0, false);
    stepProg(true);
    stepProg(true);
    require(pr.is_open && activePopupWindow() != nullptr,
            "ProgressModal must self-heal if evicted from OpenPopupStack");
    stepProg(false);
    require(!prog.isOpen() && activePopupWindow() == nullptr,
            "ProgressModal must close cleanly when should_be_open=false");
  }

  // 3. FeedbackModalHost: Choice (dynamic width >= buttons, click, Escape, chaining)
  bool opt0_clicked = false;
  bool escaped_second = false;
  svc.requestChoice({
      .severity = Severity::Warning,
      .title = "Unsaved Changes",
      .subtitle = "Map 1 of 2",
      .message = "Save changes before closing?",
      .options = {
          {.label = "Save",
           .emphasis = ButtonEmphasis::PrimaryAccent,
           .on_selected = [&]() {
             opt0_clicked = true;
             svc.requestChoice({
                 .priority = ModalPriority::Front,
                 .title = "Follow Up Choice",
                 .message = "Second modal in chain",
                 .options = {{.label = "Cancel", .emphasis = ButtonEmphasis::SubtleDismiss}},
                 .on_escape = [&]() { escaped_second = true; },
             });
           }},
          {.label = "Don't Save", .emphasis = ButtonEmphasis::DestructiveAccent},
          {.label = "Cancel", .emphasis = ButtonEmphasis::SubtleDismiss},
      },
  });
  stepHost();
  stepHost();
  ImGuiWindow *choice_popup = activePopupWindow();
  require(choice_popup != nullptr && choice_popup->Rect().GetWidth() >= 360.0f,
          "Choice modal width must expand dynamically without clipping");
  activateItem(choice_popup, choice_popup->GetID("Save###FeedbackOpt_0"), stepHost);
  require(opt0_clicked, "Clicking Choice option 0 must invoke on_selected");
  stepHost();
  stepHost();
  ImGuiWindow *chain_popup = activePopupWindow();
  require(chain_popup != nullptr &&
              std::string_view(chain_popup->Name).find("Follow Up Choice") != std::string_view::npos,
          "Chained Front choice modal must open automatically");
  ImGui::FocusWindow(chain_popup);
  pressKey(stepHost, ImGuiKey_Escape);
  require(escaped_second && !host.isModalOpen(), "Escape must invoke on_escape");

  // 4. FeedbackModalHost: Warnings ([Copy All] + [Close] + titlebar X queue advance)
  svc.postWarnings({.title = "Map Loader Warnings",
                    .warnings = {"Missing creature: Demon", "House ###dup",
                                 "Unknown spawn attr"},
                    .source = "MapLoad"});
  svc.postWarnings({.title = "Second Warnings",
                    .warnings = {"Fresh warning"},
                    .source = "MapLoad"});
  svc.postAlert({.title = "After Warnings X",
                 .summary = "Must appear after closing warnings via X"});
  stepHost();
  stepHost();
  ImGuiWindow *warn_popup = activePopupWindow();
  require(warn_popup != nullptr &&
              std::string_view(warn_popup->Name).find("###FeedbackWarningsModal") !=
                  std::string_view::npos,
          "Warnings modal must open with fixed ###FeedbackWarningsModal ID");
  imgui.clipboard.clear();
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_COPY " Copy All"), stepHost);
  require(imgui.clipboard.find("Missing creature: Demon") != std::string::npos &&
              imgui.clipboard.find("House ###dup") != std::string::npos &&
              imgui.clipboard.find("Unknown spawn attr") != std::string::npos,
          "Copy All must copy every warning verbatim");
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_XMARK " Close"), stepHost);
  stepHost();
  stepHost();
  ImGuiWindow *warn2_popup = activePopupWindow();
  require(warn2_popup != nullptr &&
              std::string_view(warn2_popup->Name).find("Second Warnings") !=
                  std::string_view::npos,
          "Closing Warnings modal must advance to next queued Warnings modal");
  activateItem(warn2_popup, warn2_popup->GetID("#CLOSE"), stepHost);
  stepHost();
  stepHost();
  ImGuiWindow *next_alert = activePopupWindow();
  require(next_alert != nullptr &&
              std::string_view(next_alert->Name).find("After Warnings X") !=
                  std::string_view::npos,
          "Closing Warnings modal via titlebar X must advance to trailing Alert");
  pressKey(stepHost, ImGuiKey_Enter);
  require(!host.isModalOpen() && !svc.hasPendingModals(),
          "Queue must drain cleanly after Warnings X close");

  // 5. Presentation::StatusBar: dock-safe side bar displays baseline & transient notice
  Presentation::StatusBar status_bar;
  auto captureStatusBarText = [&]() {
    imgui.clipboard.clear();
    runImGuiFrame([&]() {
      ImGui::LogToClipboard(0);
      status_bar.render({.feedback = &svc,
                         .baseline_text = "Ready | Client 15.25 (Canary)"});
    });
    return imgui.clipboard;
  };
  svc.clearStatus();
  const std::string baseline_rendered = captureStatusBarText();
  require(findWindowContaining(Presentation::StatusBar::kWindowName) != nullptr &&
              baseline_rendered.find("Ready | Client 15.25 (Canary)") !=
                  std::string::npos,
          "StatusBar must render baseline text when idle");
  svc.postStatus({.severity = Severity::Success,
                  .summary = "Saved world.otbm (42 tiles)",
                  .source = "MapSave"});
  const std::string notice_rendered = captureStatusBarText();
  require(notice_rendered.find("Saved world.otbm (42 tiles)") !=
              std::string::npos,
          "StatusBar must display active transient status notice");

  // 6. FeedbackModalHost: suppressible Warnings checkbox via Close & titlebar X
  {
    TestHarness::ScopedTempDir tmp("tme_warnings_suppress_ui");
    const std::filesystem::path log_path = tmp.path / "load-warnings.log";
    FeedbackService sup_svc;
    UI::FeedbackModalHost sup_host;
    int suppressed_cb_count = 0;
    sup_svc.setLoadWarningsLogPaths({log_path});
    sup_svc.setOnLoadWarningsSuppressed([&]() { ++suppressed_cb_count; });

    auto stepSupHost = [&]() { runImGuiFrame([&]() { sup_host.render(sup_svc); }); };

    // Close button with checkbox checked suppresses future allow_suppress=true reports.
    sup_svc.postWarnings({.title = "Map Loader Warnings",
                          .summary = "Loaded 'test.otbm' with 1 warning(s).",
                          .warnings = {"Missing creature: Rat"},
                          .source = "MapLoad",
                          .allow_suppress = true});
    stepSupHost();
    stepSupHost();
    ImGuiWindow *w_sup = activePopupWindow();
    require(w_sup != nullptr && sup_host.isModalOpen(),
            "Suppressible warnings modal must open");
    const ImGuiID chk_id = w_sup->GetID(
        "Don't show this dialog again (log to load-warnings.log)###SuppressLoadWarnings");
    activateItem(w_sup, chk_id, stepSupHost);
    activateItem(w_sup, w_sup->GetID(ICON_FA_XMARK " Close"), stepSupHost);
    stepSupHost();
    require(!sup_host.isModalOpen() && !sup_svc.hasPendingModals(),
            "Closing suppressible warnings modal must clear queue");
    require(!sup_svc.showLoadWarningsDialog() && suppressed_cb_count == 1,
            "Checking suppress box + Close must disable dialogs and notify callback");

    // Subsequent allow_suppress=true warnings go to load-warnings.log with no modal.
    sup_svc.postWarnings({.title = "Map Loader Warnings",
                          .summary = "Loaded 'next.otbm' with 1 warning(s).",
                          .warnings = {"Logged silently"},
                          .source = "MapLoad",
                          .allow_suppress = true});
    require(!sup_svc.hasPendingModals(),
            "Suppressed load warnings must not queue a modal when log is writable");
    std::ifstream in(log_path, std::ios::binary);
    const std::string log_text((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    require(log_text.find("Logged silently") != std::string::npos,
            "Suppressed load warnings must be appended to load-warnings.log");

    // Non-suppressible warnings (e.g. save warnings) still open modal.
    sup_svc.postWarnings({.title = "Map Save Warnings",
                          .warnings = {"Save warning stays visible"},
                          .source = "MapSave",
                          .allow_suppress = false});
    require(sup_svc.hasPendingModals(),
            "allow_suppress=false warnings must still open modal when load warnings are suppressed");
    stepSupHost();
    stepSupHost();
    ImGuiWindow *w_save = activePopupWindow();
    require(w_save != nullptr, "Save warnings modal must render");
    activateItem(w_save, w_save->GetID(ICON_FA_XMARK " Close"), stepSupHost);

    // Titlebar X with checkbox checked also suppresses future load warnings.
    sup_svc.setShowLoadWarningsDialog(true);
    sup_svc.postWarnings({.title = "Import Map Warnings",
                          .warnings = {"Import warning"},
                          .source = "ImportMap",
                          .allow_suppress = true});
    stepSupHost();
    stepSupHost();
    ImGuiWindow *w_imp = activePopupWindow();
    require(w_imp != nullptr, "Import warnings modal must open");
    const ImGuiID chk2_id = w_imp->GetID(
        "Don't show this dialog again (log to load-warnings.log)###SuppressLoadWarnings");
    activateItem(w_imp, chk2_id, stepSupHost);
    activateItem(w_imp, w_imp->GetID("#CLOSE"), stepSupHost);
    stepSupHost();
    require(!sup_svc.showLoadWarningsDialog() && suppressed_cb_count == 2,
            "Checking suppress box + titlebar X must disable dialogs and notify callback");
  }
}

void testLoadWarningsLogAndAppSettingsRoundTrip() {
  TestHarness::ScopedTempDir tmp("tme_load_warnings_log");
  const std::filesystem::path log_path = tmp.path / "load-warnings.log";
  const std::filesystem::path rotated_path = tmp.path / "load-warnings.log.1";

  // 1) Empty / whitespace-only entries produce Empty status.
  const std::vector<std::string> empty_warns{"", "\r\n"};
  const auto empty_res = tryAppendLoadWarnings(
      std::array{log_path}, "2027-01-01 12:00:00", "Test", "", empty_warns);
  require(empty_res.status == LoadWarningsLogStatus::Empty,
          "Blank warnings must return LoadWarningsLogStatus::Empty");

  // 2) Append & rotate to .1 when file size >= max_bytes.
  const std::vector<std::string> w1{"First warning\r\nSecond warning"};
  const auto res1 = tryAppendLoadWarnings(
      std::array{log_path}, "2027-01-01 12:00:00", "Map Loader Warnings",
      "Loaded map", w1, /*max_bytes=*/64u);
  require(res1.status == LoadWarningsLogStatus::Written && res1.line_count == 2u,
          "First log write must succeed with 2 lines");
  const std::vector<std::string> w2{"Third warning after rotate"};
  const auto res2 = tryAppendLoadWarnings(
      std::array{log_path}, "2027-01-01 12:01:00", "Map Loader Warnings", "",
      w2, /*max_bytes=*/64u);
  require(res2.status == LoadWarningsLogStatus::Written &&
              std::filesystem::exists(rotated_path),
          "Exceeding max_bytes must rotate previous log to .1");
  {
    std::ifstream in_rot(rotated_path, std::ios::binary);
    const std::string rot_text((std::istreambuf_iterator<char>(in_rot)),
                               std::istreambuf_iterator<char>());
    require(rot_text.find("First warning") != std::string::npos &&
                rot_text.find("Second warning") != std::string::npos,
            "Rotated .1 log must retain prior warnings");
    std::ifstream in_cur(log_path, std::ios::binary);
    const std::string cur_text((std::istreambuf_iterator<char>(in_cur)),
                               std::istreambuf_iterator<char>());
    require(cur_text.find("Third warning after rotate") != std::string::npos,
            "New log file must contain post-rotation warning");
  }

  // 3) Unwritable/empty log path falls back to showing modal with allow_suppress=false.
  FeedbackService fb;
  fb.setLoadWarningsLogPaths({});
  fb.setShowLoadWarningsDialog(false);
  fb.postWarnings({.title = "Map Loader Warnings",
                   .warnings = {"Fallback must appear"},
                   .source = "MapLoad",
                   .allow_suppress = true});
  const auto fallback = fb.frontModal();
  require(fallback != nullptr && fallback->kind == ModalKind::Warnings &&
              !fallback->allow_suppress,
          "Failed log write must fall back to modal with allow_suppress=false");

  // 4) AppSettings persistence round-trip for editor.show_load_warnings_dialog.
  Services::ConfigService cfg;
  Services::AppSettings settings;
  settings.loadFromConfig(cfg);
  require(settings.showLoadWarningsDialog,
          "AppSettings::showLoadWarningsDialog must default to true");
  settings.showLoadWarningsDialog = false;
  settings.saveToConfig(cfg);
  Services::AppSettings reloaded;
  reloaded.loadFromConfig(cfg);
  require(!reloaded.showLoadWarningsDialog,
          "editor.show_load_warnings_dialog=false must round-trip via ConfigService");

  // 5) StoragePaths::getLoadWarningsLogPaths() ordering, dedup & SSOT filename.
  {
    TestSupport::IsolatedStorageEnv env("tme_load_warnings_paths");
    const auto paths = env.storage_paths.getLoadWarningsLogPaths();
    require(paths.size() == 2u,
            "Distinct exe and pref dirs must yield 2 load-warnings.log candidates");
    require(paths[0] == (env.platform_paths.base_dir / kLoadWarningsLogFileName)
                            .lexically_normal(),
            "Executable dir load-warnings.log must be first candidate");
    require(paths[1] == (env.platform_paths.pref_dir / kLoadWarningsLogFileName)
                            .lexically_normal(),
            "User config dir load-warnings.log must be second candidate");

    TestSupport::TempPlatformPaths same_paths(env.tmp.path, env.tmp.path);
    Services::StoragePaths dedup_storage(&same_paths);
    const auto deduped = dedup_storage.getLoadWarningsLogPaths();
    require(deduped.size() == 1u &&
                deduped[0].filename() == kLoadWarningsLogFileName,
            "Identical exe and pref dirs must deduplicate to 1 load-warnings.log path");
  }
}

} // namespace

TME_TEST_MAIN(FeedbackServiceTests) {
  try {
    testScopedOwnerToken();
    testStatusLastWriteWinsAndTtl();
    testModalPriorityChainingOwnershipAndCancellation();
    testHeadlessImGuiComponents();
    testLoadWarningsLogAndAppSettingsRoundTrip();
    std::cout << "FeedbackServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "FeedbackServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
