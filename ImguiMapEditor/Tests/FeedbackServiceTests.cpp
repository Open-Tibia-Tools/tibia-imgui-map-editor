#include "Core/Feedback/IFeedbackSink.h"
#include "Core/ScopedOwnerToken.h"
#include "Presentation/StatusBar.h"
#include "Services/Feedback/FeedbackService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/ProgressModal.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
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
}

} // namespace

TME_TEST_MAIN(FeedbackServiceTests) {
  try {
    testScopedOwnerToken();
    testStatusLastWriteWinsAndTtl();
    testModalPriorityChainingOwnershipAndCancellation();
    testHeadlessImGuiComponents();
    std::cout << "FeedbackServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "FeedbackServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
