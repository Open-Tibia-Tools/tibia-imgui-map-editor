#include "Core/Feedback/IDirtyDraftGuard.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IFileDialogService.h"
#include "Core/ScopedOwnerToken.h"
#include "Presentation/StatusBar.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Feedback/LoadWarningsLogWriter.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/FeedbackLogDrawer.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/ProgressModal.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;
using namespace std::chrono_literals;

constexpr std::string_view kPtDirUtf8 =
    "pasta;teste_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9";
constexpr std::string_view kPtLogFileUtf8 =
    "load;warnings_cora\xC3\xA7\xC3\xA3o.log";

static_assert(std::is_same_v<Core::FileDialogOwnerToken, Core::ScopedOwnerToken>,
              "FileDialogOwnerToken must alias ScopedOwnerToken");
static_assert(std::is_same_v<Core::ScopedFileDialogOwner, Core::ScopedOwner>,
              "ScopedFileDialogOwner must alias ScopedOwner");
static_assert(std::is_same_v<FeedbackOwnerToken, Core::ScopedOwnerToken>,
              "FeedbackOwnerToken must alias ScopedOwnerToken");
static_assert(std::is_same_v<ScopedFeedbackOwner, Core::ScopedOwner>,
              "ScopedFeedbackOwner must alias ScopedOwner");

[[nodiscard]] std::string readFileUtf8(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  require(in.is_open(), "Failed to open file: " + Utils::fromUtf8Path(p));
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

void testScopedOwnerTokenAndSettings(const fs::path &root) {
  Core::ScopedOwnerToken empty_tok;
  require(!empty_tok.isAlive() && !empty_tok.isBound(),
          "Default-constructed ScopedOwnerToken must be dead and unbound");

  Core::ScopedOwnerToken dangling_tok;
  {
    Core::ScopedOwner owner;
    const auto tok1 = owner.token();
    require(tok1.isAlive() && tok1.isBound(), "Fresh owner token must be alive");
    owner.cancelPending();
    require(!tok1.isAlive() && tok1.isBound(),
            "cancelPending must invalidate old token while owner lives");
    dangling_tok = owner.token();
    require(dangling_tok.isAlive(), "New token after cancelPending must be alive");
  }
  require(!dangling_tok.isAlive() && !dangling_tok.isBound(),
          "Destroying ScopedOwner must invalidate and unbind issued tokens");

  // AppSettings::showLoadWarningsDialog round-trip under [general]
  const fs::path cfg_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  fs::create_directories(cfg_dir);
  const fs::path cfg_path = cfg_dir / "config.toml";
  {
    Services::ConfigService cfg(cfg_path);
    Services::AppSettings settings;
    require(settings.showLoadWarningsDialog,
            "showLoadWarningsDialog must default to true");
    settings.showLoadWarningsDialog = false;
    settings.saveToConfig(cfg);
    require(cfg.save(), "ConfigService::save failed");
  }
  const std::string raw_toml = readFileUtf8(cfg_path);
  require(raw_toml.find("[general]") != std::string::npos &&
              raw_toml.find("show_load_warnings_dialog = false") !=
                  std::string::npos,
          "config.toml must serialize show_load_warnings_dialog under [general]");
  {
    Services::ConfigService cfg(cfg_path);
    require(cfg.load(), "ConfigService::load failed");
    Services::AppSettings reloaded;
    reloaded.loadFromConfig(cfg);
    require(!reloaded.showLoadWarningsDialog,
            "Reloaded showLoadWarningsDialog must be false");
  }
}

void testLoadWarningsLogWriterAndRotation(const fs::path &root) {
  const fs::path utf8_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  fs::create_directories(utf8_dir);
  const fs::path log_path = utf8_dir / Utils::toUtf8Path(kPtLogFileUtf8);

  const std::vector<std::string> raw_warnings{
      "First warning\r\n   \r\nSecond warning with a\xC3\xA7\xC3\xA3o;semi",
      "\r\n\t  \r\n",
      "Third line\nFourth line\r",
  };
  const std::array<fs::path, 1> candidates{log_path};
  const auto r1 = LoadWarningsLogWriter::append(
      candidates, "Map Loader Warnings", raw_warnings);
  require(r1.status == LoadWarningsLogWriter::WriteStatus::Written &&
              r1.path == log_path && r1.error.empty(),
          "LoadWarningsLogWriter::append failed on UTF-8+';' path: " + r1.error);

  const std::string text1 = readFileUtf8(log_path);
  require(text1.find("] Map Loader Warnings (4)\n") != std::string::npos &&
              text1.find("  First warning\n") != std::string::npos &&
              text1.find("  Second warning with a\xC3\xA7\xC3\xA3o;semi\n") !=
                  std::string::npos &&
              text1.find("  Third line\n  Fourth line\n") != std::string::npos &&
              text1.find('\r') == std::string::npos,
          "Log block must normalize CRLF, drop blank lines, and preserve UTF-8+';'");

  // Second append must preserve first block
  const std::vector<std::string> more{"Another warning"};
  const auto r2 =
      LoadWarningsLogWriter::append(candidates, "Save Warnings", more);
  require(r2.status == LoadWarningsLogWriter::WriteStatus::Written,
          "Second append failed");
  const std::string text2 = readFileUtf8(log_path);
  require(text2.find("Map Loader Warnings (4)") != std::string::npos &&
              text2.find("Save Warnings (1)") != std::string::npos,
          "Second append must preserve existing log contents");

  // 5 MiB rotation check using actual kMaxLogBytes
  const fs::path rot_path = utf8_dir / Utils::toUtf8Path("rot;a\xC3\xA7\xC3\xA3o.log");
  const fs::path rot_backup = Utils::appendUtf8Suffix(rot_path, ".1");
  {
    std::ofstream f(rot_path, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to seed 5 MiB log file");
    const std::string chunk(65536u, 'A');
    for (size_t written = 0u; written < LoadWarningsLogWriter::kMaxLogBytes;
         written += chunk.size()) {
      f.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    require(f.good(), "Failed writing 5 MiB seed");
  }
  const std::array<fs::path, 1> rot_cands{rot_path};
  const auto r3 = LoadWarningsLogWriter::append(rot_cands, "Rotated", more);
  require(r3.status == LoadWarningsLogWriter::WriteStatus::Written,
          "5 MiB rotation append failed: " + r3.error);
  require(fs::exists(rot_backup) &&
              fs::file_size(rot_backup) >= LoadWarningsLogWriter::kMaxLogBytes,
          "Old 5 MiB log must rotate to <path>.1");
  const std::string post_rot = readFileUtf8(rot_path);
  require(post_rot.size() < 1024u &&
              post_rot.find("Rotated (1)") != std::string::npos,
          "Fresh rotated log must contain only new block");

  // Candidate fallback & total failure handling (directory cannot be opened as file)
  const fs::path dir_as_file = utf8_dir / "blocked_dir";
  fs::create_directories(dir_as_file);
  const fs::path fallback_file = utf8_dir / "fallback.log";
  const std::array<fs::path, 2> fallback_cands{dir_as_file, fallback_file};
  const auto r_fb =
      LoadWarningsLogWriter::append(fallback_cands, "Fallback", more);
  require(r_fb.status == LoadWarningsLogWriter::WriteStatus::Written &&
              r_fb.path == fallback_file,
          "Writer must fall back to next candidate path on failure");

  const std::array<fs::path, 1> fail_cands{dir_as_file};
  const auto r_fail =
      LoadWarningsLogWriter::append(fail_cands, "WillFail", more);
  require(r_fail.status == LoadWarningsLogWriter::WriteStatus::Failed &&
              !r_fail.error.empty(),
          "Writer must return Failed when all candidate paths fail");

  // Whitespace-only warnings must not create or append empty (0) header blocks
  const fs::path blank_path = utf8_dir / "blank_only.log";
  const std::vector<std::string> blank_warnings{"   ", "\r\n\t  \r\n"};
  const std::array<fs::path, 1> blank_cands{blank_path};
  const auto r_blank = LoadWarningsLogWriter::append(
      blank_cands, "BlankOnly", blank_warnings);
  require(r_blank.status == LoadWarningsLogWriter::WriteStatus::Written &&
              !fs::exists(blank_path),
          "Whitespace-only warnings must skip writing empty header blocks");

  // Second rotation safely replaces existing .1 via atomic moveFileReplace
  {
    std::ofstream f(rot_path, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to seed second 5 MiB rotation");
    const std::string chunk(65536u, 'B');
    for (size_t written = 0u; written < LoadWarningsLogWriter::kMaxLogBytes;
         written += chunk.size()) {
      f.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    require(f.good(), "Failed writing second 5 MiB seed");
  }
  const std::vector<std::string> after_rot2{"Post second rotation"};
  const auto r4 = LoadWarningsLogWriter::append(rot_cands, "Rotated2", after_rot2);
  require(r4.status == LoadWarningsLogWriter::WriteStatus::Written &&
              fs::exists(rot_backup) &&
              fs::file_size(rot_backup) >= LoadWarningsLogWriter::kMaxLogBytes,
          "Second rotation must atomically replace existing .1 backup");
  const std::string backup_head = readFileUtf8(rot_backup).substr(0, 16);
  require(backup_head == std::string(16u, 'B'),
          "Replaced .1 backup must contain the newly rotated generation");
  require(readFileUtf8(rot_path).find("Post second rotation") != std::string::npos,
          "Active log after second rotation must hold new warning block");
}

void testStatusPreemptionTtlAndRingCap() {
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
                  .source = "MapLoad",
                  .ttl = 4000ms});
  require(svc.syncStatusSnapshot(seen_ver, cached) && cached.has_value() &&
              cached->summary == "Loaded map",
          "Info status must become active");

  // Higher severity preempts lower
  svc.postStatus({.severity = Severity::Warning,
                  .summary = "Missing sprite",
                  .source = "Sprites",
                  .ttl = 3000ms});
  require(svc.activeStatus().has_value() &&
              svc.activeStatus()->severity == Severity::Warning &&
              svc.activeStatus()->summary == "Missing sprite",
          "Warning must preempt Info");

  // Lower severity does NOT preempt higher while active
  svc.postStatus({.severity = Severity::Info,
                  .summary = "Low priority",
                  .source = "App",
                  .ttl = 4000ms});
  require(svc.activeStatus()->summary == "Missing sprite",
          "Info must not preempt active Warning");

  // Error preempts Warning
  svc.postStatus({.severity = Severity::Error,
                  .summary = "Save failed",
                  .source = "MapSave",
                  .ttl = 2000ms});
  require(svc.activeStatus()->severity == Severity::Error &&
              svc.activeStatus()->summary == "Save failed",
          "Error must preempt Warning");

  // TTL expiry
  svc.tick(t0 + 1999ms);
  require(svc.activeStatus().has_value(), "Banner must remain active before TTL");
  svc.tick(t0 + 2000ms);
  require(!svc.activeStatus().has_value(), "Banner must expire at TTL");

  // Persistent status (ttl == 0) survives arbitrary ticks until clearStatus()
  svc.postStatus({.severity = Severity::Info,
                  .summary = "Persistent mode",
                  .source = "Tool",
                  .ttl = 0ms});
  svc.tick(t0 + 60'000ms);
  require(svc.activeStatus().has_value() && svc.activeStatus()->persistent,
          "Zero-TTL status must remain persistent across ticks");
  svc.clearStatus();
  require(!svc.activeStatus().has_value(), "clearStatus must clear banner");

  // D4: Default Warning TTL is 8000ms; Info/Success remain 4000ms; explicit TTL honored
  svc.clearStatus();
  const auto t_ttl = t0 + 100'000ms;
  svc.tick(t_ttl);
  svc.postStatus({.severity = Severity::Warning,
                  .summary = "Default warning TTL",
                  .source = "TtlTest"});
  svc.tick(t_ttl + 7999ms);
  require(svc.activeStatus().has_value(),
          "Default Warning status notice must remain active at 7999ms (8s TTL)");
  svc.tick(t_ttl + 8000ms);
  require(!svc.activeStatus().has_value(),
          "Default Warning status notice must expire at 8000ms");

  svc.postStatus({.severity = Severity::Info,
                  .summary = "Default info TTL",
                  .source = "TtlTest"});
  svc.tick(t_ttl + 11999ms);
  require(svc.activeStatus().has_value(), "Default Info TTL must last 4000ms");
  svc.tick(t_ttl + 12000ms);
  require(!svc.activeStatus().has_value(), "Default Info TTL must expire at 4000ms");

  svc.postStatus({.severity = Severity::Warning,
                  .summary = "Explicit short warning TTL",
                  .source = "TtlTest",
                  .ttl = 2500ms});
  svc.tick(t_ttl + 14499ms);
  require(svc.activeStatus().has_value(), "Explicit Warning TTL must be honored");
  svc.tick(t_ttl + 14500ms);
  require(!svc.activeStatus().has_value(), "Explicit Warning TTL must expire at 2500ms");

  // Empty summary must not create ghost log entries or increment unread count
  svc.clearLog();
  svc.postStatus({.severity = Severity::Warning,
                  .summary = "",
                  .source = "GhostCheck",
                  .record_in_log = true});
  require(svc.logEntryCount() == 0u && svc.unreadWarningCount() == 0u,
          "Empty summary status notice must not append ghost log entry");

  // 200-entry ring cap, logVersion/syncLogSnapshot & accurate unread count on eviction
  svc.clearLog();
  uint64_t seen_log_ver = 0u;
  std::vector<FeedbackLogEntry> synced_log;
  require(svc.syncLogSnapshot(seen_log_ver, synced_log) && synced_log.empty(),
          "Initial syncLogSnapshot must succeed");
  require(!svc.syncLogSnapshot(seen_log_ver, synced_log),
          "Unchanged syncLogSnapshot must return false");

  for (int i = 0; i < 250; ++i) {
    svc.postStatus({.severity = (i % 10 == 0) ? Severity::Warning : Severity::Info,
                    .summary = "Entry " + std::to_string(i),
                    .source = "RingTest",
                    .ttl = 1000ms,
                    .record_in_log = true});
  }
  require(svc.syncLogSnapshot(seen_log_ver, synced_log) &&
              !svc.syncLogSnapshot(seen_log_ver, synced_log),
          "syncLogSnapshot must track logVersion changes without extra copies");
  const auto log = svc.snapshotLog();
  require(log.size() == FeedbackService::kMaxLogEntries &&
              synced_log.size() == FeedbackService::kMaxLogEntries &&
              svc.logEntryCount() == FeedbackService::kMaxLogEntries,
          "Session log must cap strictly at 200 entries");
  require(log.front().summary == "Entry 50" && log.back().summary == "Entry 249",
          "Circular buffer must evict oldest entries first");
  require(svc.unreadWarningCount() == 20u,
          "Unread warning count must decrement when unread warnings are evicted past 200-cap");
  svc.markLogRead();
  require(svc.unreadWarningCount() == 0u && svc.logEntryCount() == 200u,
          "markLogRead clears unread count while retaining entries");
  svc.clearLog();
  require(svc.logEntryCount() == 0u && svc.unreadWarningCount() == 0u &&
              svc.syncLogSnapshot(seen_log_ver, synced_log) && synced_log.empty(),
          "clearLog empties buffer, unread count, and bumps logVersion");
}

void testModalPriorityChainingOwnershipAndCancellation(const fs::path &root) {
  FeedbackService svc;

  // 1. Priority ordering & ModalPriority::Front FIFO preservation (P1-12)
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

  // While Front1 is active, another Front modal queues behind existing Front2
  // (never yanking the active modal or reversing Front FIFO order).
  svc.postAlert({.priority = ModalPriority::Front,
                 .title = "Front3",
                 .summary = "Third urgent front"});
  auto still_front1 = svc.frontModal();
  require(still_front1 && still_front1->id == snap1->id,
          "Active front modal must remain stable until resolved");
  require(svc.resolveFrontAlert(snap1->id), "resolveFrontAlert must pop Front1");

  // Snapshot remains immutable & valid even after popping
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
                     // Re-entrant call into FeedbackService while inside callback!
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

  // 3. ScopedOwnerToken expiration (pre-expired, queued-expired, pre-resolve-expired)
  bool expired_fired = false;
  {
    ScopedFeedbackOwner owner;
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
    ScopedFeedbackOwner owner;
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
    ScopedFeedbackOwner owner;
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

  // 5. postWarnings suppression + write-failure fallback to modal
  const fs::path utf8_dir = root / Utils::toUtf8Path(kPtDirUtf8);
  const fs::path log_file = utf8_dir / Utils::toUtf8Path("svc;a\xC3\xA7\xC3\xA3o.log");
  const fs::path blocked_dir = utf8_dir / "unwritable_warnings_dir";
  fs::create_directories(blocked_dir);
  bool show_pref = true;
  int setter_calls = 0;
  svc.setCallbacks({
      .should_show_load_warnings_dialog = [&]() { return show_pref; },
      .set_show_load_warnings_dialog = [&](bool v) { show_pref = v; ++setter_calls; },
      .get_warnings_log_paths = [&]() { return std::vector<fs::path>{log_file}; },
  });
  svc.postWarnings({.title = "Map Loader Warnings",
                    .warnings = {"Missing creature: Rat", "Unknown tile flag"},
                    .source = "MapLoad"});
  auto w1 = svc.frontModal();
  require(w1 && w1->kind == ModalKind::Warnings && w1->respect_suppress_preference &&
              w1->details.size() == 2u,
          "postWarnings must push Warnings modal when showLoadWarningsDialog=true");
  require(svc.resolveFrontWarnings(true, w1->id) && !show_pref && setter_calls == 1,
          "Suppressing warnings modal must persist showLoadWarningsDialog=false");

  // Suppressed -> writes to UTF-8+';' log file and skips modal
  svc.postWarnings({.title = "Suppressed Load Warnings",
                    .warnings = {"Logged warning 1", "Logged warning 2"},
                    .source = "MapLoad"});
  require(!svc.hasPendingModals(), "Suppressed warnings skip modal when log write succeeds");
  const std::string written = readFileUtf8(log_file);
  require(written.find("Suppressed Load Warnings (2)") != std::string::npos &&
              written.find("Logged warning 1") != std::string::npos,
          "Suppressed warnings must be written to load-warnings.log");

  // Log write failure -> falls back to modal with respect_suppress_preference=false
  svc.setCallbacks({
      .should_show_load_warnings_dialog = [&]() { return false; },
      .set_show_load_warnings_dialog = [&](bool v) { show_pref = v; },
      .get_warnings_log_paths = [&]() { return std::vector<fs::path>{blocked_dir}; },
  });
  svc.postWarnings({.title = "Must Not Be Lost", .warnings = {"Critical warning"}, .source = "MapLoad"});
  auto w_fb = svc.frontModal();
  require(w_fb && w_fb->kind == ModalKind::Warnings && !w_fb->respect_suppress_preference &&
              w_fb->message.find("Failed to write load-warnings.log") != std::string::npos,
          "Log write failure must fall back to Warnings modal without suppress option");
  require(svc.resolveFrontWarnings(true, w_fb->id), "resolve fallback modal");

  // 6. Concurrent producer safety
  constexpr int kThreads = 4, kPerThread = 25;
  {
    std::vector<std::jthread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
      workers.emplace_back([&, t]() {
        for (int i = 0; i < kPerThread; ++i) {
          svc.postStatus({.severity = Severity::Info, .summary = "T" + std::to_string(t) + "_" + std::to_string(i), .source = "MT"});
          svc.postAlert({.title = "MTAlert", .summary = "Worker alert"});
        }
      });
    }
  }
  size_t resolved = 0u;
  while (auto m = svc.frontModal()) { require(svc.resolveFrontAlert(m->id), "resolve MT alert"); ++resolved; }
  require(resolved == static_cast<size_t>(kThreads * kPerThread), "All concurrent alerts must resolve");
}

void testHeadlessImGuiComponents(const fs::path &root) {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |=
      ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;

  // 1. FeedbackBanner across themes, title+message height (P1-9), narrow stacking & click
  for (const ThemeType theme : {ThemeType::DocumentDark, ThemeType::DocumentLight}) {
    ApplyTheme(theme);
    bool action_clicked = false;
    ImVec2 banner_origin{};
    float banner_h = 0.0f;
    float msg_only_h = 0.0f;
    float group_max_y = 0.0f;
    float narrow_stacked_h = 0.0f;
    auto stepBanner = [&]() {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 340.0f), ImGuiCond_Always);
        ImGui::Begin("##BannerHost");
        banner_origin = ImGui::GetCursorScreenPos();
        const auto res = UI::Widgets::renderFeedbackBanner({
            .severity = Severity::Warning,
            .message = "Overwrite existing tiles will replace map contents.",
            .title = "Destructive Import Mode",
            .action_label = "Learn More",
            .action_tooltip = "Inspect import behavior",
        });
        banner_h = res.rendered_height;
        group_max_y = ImGui::GetItemRectMax().y;
        action_clicked |= res.action_clicked;

        const auto msg_only = UI::Widgets::renderFeedbackBanner({
            .severity = Severity::Warning,
            .message = "Overwrite existing tiles will replace map contents.",
            .id = "##MsgOnlyBanner",
        });
        msg_only_h = msg_only.rendered_height;
        ImGui::End();

        // Narrow host with inline action stacks action below text instead of overlapping
        ImGui::SetNextWindowPos(ImVec2(520.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(210.0f, 220.0f), ImGuiCond_Always);
        ImGui::Begin("##NarrowBannerHost");
        const auto narrow_res = UI::Widgets::renderFeedbackBanner({
            .severity = Severity::Error,
            .message = "Very narrow error message text.",
            .title = "Narrow Title",
            .action_label = "Inspect Details",
            .id = "##NarrowBanner",
        });
        narrow_stacked_h = narrow_res.rendered_height;
        ImGui::End();
      });
    };
    stepBanner();
    ImGuiWindow *win = findWindowContaining("##BannerHost");
    require(banner_h > msg_only_h + 6.0f && win != nullptr,
            "FeedbackBanner with title+message must reserve extra height for title");
    require(group_max_y <= banner_origin.y + banner_h + 1.0f,
            "FeedbackBanner title+message text must not overflow bottom border (P1-9)");
    require(narrow_stacked_h > banner_h,
            "Narrow FeedbackBanner with action button must stack vertically instead of overlapping");
    clickScreenPos(stepBanner, win->InnerRect.Max.x - 42.0f,
                   banner_origin.y + banner_h * 0.5f);
    require(action_clicked, "Clicking FeedbackBanner inline action must fire");
  }

  // 2. FeedbackModalHost: Alert ([Copy Details] + [OK])
  bool show_warnings_pref = true;
  FeedbackService svc({
      .should_show_load_warnings_dialog = [&]() { return show_warnings_pref; },
      .set_show_load_warnings_dialog = [&](bool show) { show_warnings_pref = show; },
  });
  UI::FeedbackModalHost host;
  TestSupport::MockFileDialogService mock_dialogs;
  svc.postAlert({.severity = Severity::Error,
                 .title = "Failed to Save Map",
                 .summary = "Access denied writing world.otbm.",
                 .details = {"Win32 error 5: Access is denied."},
                 .source = "MapSave"});
  auto stepHost = [&]() { runImGuiFrame([&]() { host.render(svc, &mock_dialogs); }); };
  stepHost();
  stepHost();
  ImGuiWindow *alert_popup = activePopupWindow();
  require(alert_popup != nullptr && host.isModalOpen(), "Alert popup must open");
  require(std::string_view(alert_popup->Name).find("###FeedbackAlertModal") !=
              std::string_view::npos,
          "Alert modal must use fixed ###FeedbackAlertModal ID (P1-2)");
  // Self-healing eviction guard (P0-2): externally closing OpenPopupStack must recover
  ImGui::ClosePopupToLevel(0, false);
  stepHost();
  stepHost();
  alert_popup = activePopupWindow();
  require(alert_popup != nullptr && host.isModalOpen(),
          "FeedbackModalHost must self-heal if evicted from OpenPopupStack (P0-2)");
  activateItem(alert_popup, alert_popup->GetID(ICON_FA_COPY " Copy Details"), stepHost);
  require(imgui.clipboard.find("Access is denied.") != std::string::npos && host.isModalOpen(),
          "Copy Details must populate clipboard and keep alert open");
  // Pressing Enter while Copy Details is keyboard-focused must NOT dismiss Alert (P1-11)
  ImGui::FocusWindow(alert_popup);
  ImGui::SetFocusID(alert_popup->GetID(ICON_FA_COPY " Copy Details"), alert_popup);
  GImGui->NavCursorVisible = true;
  pressKey(stepHost, ImGuiKey_Enter);
  require(host.isModalOpen() && svc.hasPendingModals(),
          "Enter while Copy Details is focused must not dismiss Alert (P1-11)");
  GImGui->NavId = 0;
  GImGui->NavCursorVisible = false;
  pressKey(stepHost, ImGuiKey_Enter);
  require(!host.isModalOpen() && !svc.hasPendingModals(), "Enter resolves Alert");

  // 2b. ProgressModal self-healing eviction guard (P0-2)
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
            "ProgressModal must self-heal if evicted from OpenPopupStack (P0-2)");
    stepProg(false);
    require(!prog.isOpen() && activePopupWindow() == nullptr,
            "ProgressModal must close cleanly when should_be_open=false");
  }

  // 3. FeedbackModalHost: Choice (dynamic width >= buttons, click, Escape, chaining)
  bool opt0_clicked = false;
  bool escaped_second = false;
  svc.requestChoice({
      .severity = Severity::Warning,
      .title = "File Changed on Disk",
      .subtitle = "Map 1 of 2",
      .message = "The map file changed externally on disk.",
      .options = {
          {.label = "Overwrite Disk File",
           .emphasis = ButtonEmphasis::DestructiveAccent,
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
          {.label = "Save As New Copy...", .emphasis = ButtonEmphasis::SecondaryNeutral},
          {.label = "Cancel", .emphasis = ButtonEmphasis::SubtleDismiss},
      },
  });
  stepHost();
  stepHost();
  ImGuiWindow *choice_popup = activePopupWindow();
  require(choice_popup != nullptr && choice_popup->Rect().GetWidth() >= 480.0f,
          "Choice modal width must expand dynamically without clipping");
  activateItem(choice_popup, choice_popup->GetID("Overwrite Disk File###FeedbackOpt_0"), stepHost);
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

  // 4. FeedbackModalHost: Warnings (Copy All, Select + Copy Selected, Export, Suppress)
  const fs::path export_path = root / Utils::toUtf8Path(kPtDirUtf8) /
                               Utils::toUtf8Path("exported;a\xC3\xA7\xC3\xA3o.log");
  mock_dialogs.next_save_result = {Core::FileDialogOutcome::Selected, {export_path}, {}};
  show_warnings_pref = true;
  svc.postWarnings({.title = "Map Loader Warnings",
                    .warnings = {"Missing creature: Demon", "Missing house 42", "Unknown spawn attr"},
                    .source = "MapLoad"});
  stepHost();
  stepHost();
  ImGuiWindow *warn_popup = activePopupWindow();
  require(warn_popup != nullptr, "Warnings modal must open");
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_COPY " Copy All"), stepHost);
  require(imgui.clipboard.find("Missing creature: Demon") != std::string::npos &&
              imgui.clipboard.find("Unknown spawn attr") != std::string::npos,
          "Copy All must copy every warning line");
  ImGuiWindow *list_child = findWindowContaining("##WarningsMultiSelectList");
  require(list_child != nullptr, "##WarningsMultiSelectList child missing");
  clickScreenPos(stepHost, list_child->InnerRect.Min.x + 24.0f, list_child->InnerRect.Min.y + 8.0f);
  imgui.clipboard.clear();
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_COPY " Copy Selected"), stepHost);
  require(imgui.clipboard == "Missing creature: Demon", "Copy Selected mismatch");
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_FILE_EXPORT " Export..."), stepHost);
  require(mock_dialogs.save_dialog_calls == 1, "Export button must invoke save dialog");
  mock_dialogs.drainMainThreadCallbacks();
  require(fs::is_regular_file(export_path) &&
              readFileUtf8(export_path).find("Missing house 42") != std::string::npos,
          "Export must write warnings atomically to UTF-8+';' path");
  activateItem(warn_popup,
               warn_popup->GetID("Don't show this dialog again (log warnings to load-warnings.log)"),
               stepHost);
  activateItem(warn_popup, warn_popup->GetID(ICON_FA_XMARK " Close"), stepHost);
  require(!host.isModalOpen() && !show_warnings_pref && !svc.showLoadWarningsDialog(),
          "Suppress checkbox + Close must disable showLoadWarningsDialog");

  // 4b. P0-1: LoadWarningsDialog titlebar 'X' must resolve without deadlocking queue,
  //     P1-5: stale export callback cancelled on close, P1-6: '##'/'###' rendered verbatim
  show_warnings_pref = true;
  svc.setShowLoadWarningsDialogPreference(true);
  svc.postWarnings({.title = "Hash Warnings",
                    .warnings = {"C:/Maps/test##v2/world.otbm",
                                 "House ###dup",
                                 "Other ###dup"},
                    .source = "MapLoad"});
  svc.postWarnings({.title = "Second Warnings",
                    .warnings = {"Fresh warning"},
                    .source = "MapLoad"});
  svc.postAlert({.title = "After Warnings X",
                 .summary = "Must appear after closing warnings via X"});
  stepHost();
  stepHost();
  ImGuiWindow *x_warn_popup = activePopupWindow();
  require(x_warn_popup != nullptr &&
              std::string_view(x_warn_popup->Name).find("###FeedbackWarningsModal") !=
                  std::string_view::npos,
          "Warnings modal must use fixed ###FeedbackWarningsModal ID");
  // P1-6: Select row 1 ("House ###dup") and row 2 ("Other ###dup") independently without ID collision
  ImGuiWindow *hash_list = findWindowContaining("##WarningsMultiSelectList");
  require(hash_list != nullptr, "##WarningsMultiSelectList child missing in hash test");
  const float row_h = ImGui::GetTextLineHeightWithSpacing();
  const float row_half = ImGui::GetTextLineHeight() * 0.5f;
  const float list_top =
      hash_list->InnerRect.Min.y + ImGui::GetStyle().WindowPadding.y;
  clickScreenPos(stepHost, hash_list->InnerRect.Min.x + 24.0f,
                 list_top + row_h * 1.0f + row_half);
  imgui.clipboard.clear();
  activateItem(x_warn_popup, x_warn_popup->GetID(ICON_FA_COPY " Copy Selected"), stepHost);
  require(imgui.clipboard == "House ###dup",
          "P1-6: Warning containing '###' must select and copy verbatim");
  clickScreenPos(stepHost, hash_list->InnerRect.Min.x + 24.0f,
                 list_top + row_h * 2.0f + row_half);
  imgui.clipboard.clear();
  activateItem(x_warn_popup, x_warn_popup->GetID(ICON_FA_COPY " Copy Selected"), stepHost);
  require(imgui.clipboard == "Other ###dup",
          "P1-6: Distinct warnings sharing '###dup' suffix must not collide in ImGui IDs");
  // Trigger pending export before closing via X so stale callback cancellation is tested (P1-5)
  const fs::path stale_export_path = root / "stale_export_should_not_write.log";
  mock_dialogs.next_save_result = {Core::FileDialogOutcome::Selected, {stale_export_path}, {}};
  const int calls_before = mock_dialogs.save_dialog_calls;
  activateItem(x_warn_popup, x_warn_popup->GetID(ICON_FA_FILE_EXPORT " Export..."), stepHost);
  require(mock_dialogs.save_dialog_calls == calls_before + 1, "Export dialog must start");
  // Click titlebar X (#CLOSE) on LoadWarningsDialog (P0-1)!
  activateItem(x_warn_popup, x_warn_popup->GetID("#CLOSE"), stepHost);
  stepHost();
  stepHost();
  // Drain stale save callback after modal 2 is open -> owner token was cancelled so no file written!
  mock_dialogs.drainMainThreadCallbacks();
  require(!fs::exists(stale_export_path),
          "P1-5: Closing Warnings modal must cancel pending export callback");
  ImGuiWindow *warn2_popup = activePopupWindow();
  require(warn2_popup != nullptr &&
              std::string_view(warn2_popup->Name).find("Second Warnings") !=
                  std::string_view::npos,
          "Closing LoadWarningsDialog via titlebar X must resolve cleanly and advance modal queue (P0-1)");
  activateItem(warn2_popup, warn2_popup->GetID("#CLOSE"), stepHost);
  stepHost();
  stepHost();
  ImGuiWindow *next_alert = activePopupWindow();
  require(next_alert != nullptr &&
              std::string_view(next_alert->Name).find("After Warnings X") !=
                  std::string_view::npos,
          "Queue must advance to trailing Alert after second Warnings X close");
  pressKey(stepHost, ImGuiKey_Enter);
  require(!host.isModalOpen() && !svc.hasPendingModals(),
          "Queue must drain cleanly after LoadWarningsDialog X close");

  // 5. FeedbackLogDrawer (ImGui::Begin non-docking window): open, Copy All, Clear, Close
  UI::FeedbackLogDrawer drawer;
  drawer.open();
  auto stepDrawer = [&]() { runImGuiFrame([&]() { drawer.render(svc); }); };
  stepDrawer();
  stepDrawer();
  ImGuiWindow *drawer_win = findWindowContaining("###FeedbackLogDrawer");
  require(drawer_win != nullptr && drawer.isOpen() && svc.unreadWarningCount() == 0u,
          "FeedbackLogDrawer must open and mark warnings read");
  imgui.clipboard.clear();
  activateItem(drawer_win, drawer_win->GetID(ICON_FA_COPY " Copy All"), stepDrawer);
  require(!imgui.clipboard.empty(), "Log drawer Copy All must populate clipboard");
  activateItem(drawer_win, drawer_win->GetID(ICON_FA_TRASH_CAN " Clear"), stepDrawer);
  require(svc.logEntryCount() == 0u, "Log drawer Clear must empty service log");
  activateItem(drawer_win, drawer_win->GetID(ICON_FA_XMARK " Close"), stepDrawer);
  require(!drawer.isOpen(), "Log drawer Close must dismiss window");
  drawer.open();
  stepDrawer();
  drawer.close();
  stepDrawer();
  require(!drawer.isOpen() && activePopupWindow() == nullptr,
          "FeedbackLogDrawer::close() must close cleanly with zero popup leak");

  // 6. Presentation::StatusBar: dock-safe side bar, sprite debounce, badge click
  Presentation::StatusBar status_bar;
  svc.postWarnings({.title = "StatusBar Badge Check",
                    .warnings = {"Warn A", "Warn B", "Warn C"},
                    .source = "MapLoad",
                    .respect_suppress_preference = false});
  const auto t0 = std::chrono::steady_clock::time_point{50'000ms};
  Presentation::StatusBarResult sb_res{};
  auto stepStatusBar = [&](size_t pending, std::chrono::steady_clock::time_point now) {
    runImGuiFrame([&]() {
      sb_res = status_bar.render({.feedback = &svc,
                                  .baseline_text = "Ready | Client 15.25 (Canary)",
                                  .pending_sprite_loads = pending,
                                  .now = now});
    });
  };
  stepStatusBar(10u, t0);
  require(sb_res.rendered_height >= ImGui::GetFrameHeight() &&
              !status_bar.isSpriteStreamingPillVisible(),
          "Small pending count must debounce before 250ms");
  stepStatusBar(10u, t0 + 250ms);
  require(status_bar.isSpriteStreamingPillVisible(), "Debounce >= 250ms shows pill");
  stepStatusBar(0u, t0 + 300ms);
  require(!status_bar.isSpriteStreamingPillVisible(), "Zero pending hides pill");
  stepStatusBar(428u, t0 + 400ms);
  require(status_bar.isSpriteStreamingPillVisible(), ">32 pending shows pill immediately");
  ImGuiWindow *sb_win = findWindowContaining(Presentation::StatusBar::kWindowName);
  require(sb_win != nullptr, "StatusBar sidebar window must exist");
  bool opened_log = false;
  auto stepClickBadge = [&]() {
    stepStatusBar(428u, t0 + 420ms);
    opened_log |= sb_res.open_log_drawer_requested;
  };
  activateItem(sb_win, sb_win->GetID("###StatusBarWarningsBadge"), stepClickBadge);
  require(opened_log, "Clicking StatusBar warnings badge must request log drawer");
}

} // namespace

int main() {
  try {
    TestHarness::ScopedTempDir tmp("tme_feedback_service");
    testScopedOwnerTokenAndSettings(tmp.path);
    testLoadWarningsLogWriterAndRotation(tmp.path);
    testStatusPreemptionTtlAndRingCap();
    testModalPriorityChainingOwnershipAndCancellation(tmp.path);
    testHeadlessImGuiComponents(tmp.path);
    std::cout << "FeedbackServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "FeedbackServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
