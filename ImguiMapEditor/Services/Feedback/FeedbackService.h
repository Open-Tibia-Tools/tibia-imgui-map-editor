#pragma once

#include "Core/Feedback/IFeedbackSink.h"

#include <atomic>
#include <boost/circular_buffer.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Services::UserFeedback {

enum class ModalKind : uint8_t {
  Alert,
  Choice,
  Warnings,
};

struct ChoiceOptionSnapshot {
  std::string label;
  std::string icon;
  std::string tooltip;
  Core::UserFeedback::ButtonEmphasis emphasis =
      Core::UserFeedback::ButtonEmphasis::SecondaryNeutral;
};

struct ModalSnapshot {
  uint64_t id = 0;
  ModalKind kind = ModalKind::Alert;
  Core::UserFeedback::Severity severity = Core::UserFeedback::Severity::Info;
  std::string title;
  std::string subtitle;
  std::string message;
  std::vector<std::string> details;
  std::string source;
  std::string ok_label = "OK";
  bool allow_copy = true;
  bool respect_suppress_preference = true;
  std::vector<ChoiceOptionSnapshot> options;
};

struct ActiveStatusBanner {
  Core::UserFeedback::Severity severity = Core::UserFeedback::Severity::Info;
  std::string summary;
  std::string source;
  bool persistent = false;
};

struct FeedbackLogEntry {
  uint64_t id = 0;
  std::chrono::system_clock::time_point timestamp{};
  Core::UserFeedback::Severity severity = Core::UserFeedback::Severity::Info;
  std::string source;
  std::string summary;
  std::vector<std::string> details;
};

struct FeedbackServiceCallbacks {
  std::function<bool()> should_show_load_warnings_dialog;
  std::function<void(bool)> set_show_load_warnings_dialog;
  std::function<std::vector<std::filesystem::path>()> get_warnings_log_paths;
};

/**
 * Concrete implementation of Core::UserFeedback::IFeedbackSink.
 *
 * Concurrency & snapshot contract:
 *  - Producers may call postStatus/postAlert/requestChoice/postWarnings from
 *    any thread (guarded by mutex_).
 *  - UI queries and resolutions run on the main thread.
 *  - frontModal() returns an immutable shared_ptr<const ModalSnapshot> (never a
 *    raw pointer/reference into the internal deque).
 *  - resolveFront*() and escapeFrontModal() pop the front modal under mutex_,
 *    release mutex_, re-verify owner_token liveness, and then invoke callbacks
 *    so re-entrant modal chaining never deadlocks.
 */
class FeedbackService final : public Core::UserFeedback::IFeedbackSink {
public:
  static constexpr size_t kMaxLogEntries = 200u;

  FeedbackService();
  explicit FeedbackService(FeedbackServiceCallbacks callbacks);
  ~FeedbackService() override = default;

  FeedbackService(const FeedbackService &) = delete;
  FeedbackService &operator=(const FeedbackService &) = delete;

  // Configuration (dependency injection for settings & log path resolution)
  void setCallbacks(FeedbackServiceCallbacks callbacks);
  void setShowLoadWarningsDialogPreference(bool show) noexcept;
  [[nodiscard]] bool showLoadWarningsDialog() const noexcept;

  // Core::UserFeedback::IFeedbackSink
  void postStatus(Core::UserFeedback::StatusNotice notice) override;
  void postAlert(Core::UserFeedback::AlertRequest request) override;
  void requestChoice(Core::UserFeedback::ChoiceRequest request) override;
  void postWarnings(Core::UserFeedback::WarningsReportRequest request) override;
  void cancelForSession(uint64_t session_id) override;

  // Shutdown & lifecycle cleanup (drops queued modals without firing callbacks)
  void cancelAllPendingModals();

  // Main-thread modal queue queries & resolution
  [[nodiscard]] std::shared_ptr<const ModalSnapshot> frontModal();
  // Read-only modal queue inspection queries for UI gating and test assertions.
  [[nodiscard]] size_t pendingModalCount() const;
  [[nodiscard]] bool hasPendingModals() const;

  bool resolveFrontAlert(uint64_t expected_modal_id = 0);
  bool resolveFrontChoice(size_t option_idx, uint64_t expected_modal_id = 0);
  bool escapeFrontModal(uint64_t expected_modal_id = 0);
  bool resolveFrontWarnings(bool suppress_future,
                            uint64_t expected_modal_id = 0);

  // Transient status banner lifecycle & zero-alloc polling
  void tick(std::chrono::steady_clock::time_point now);
  void clearStatus();
  [[nodiscard]] std::optional<ActiveStatusBanner> activeStatus() const;
  bool syncStatusSnapshot(uint64_t &last_seen_version,
                          std::optional<ActiveStatusBanner> &out) const;

  // Bounded session log & unread warning badge state
  [[nodiscard]] std::vector<FeedbackLogEntry> snapshotLog() const;
  [[nodiscard]] uint64_t logVersion() const noexcept {
    return log_version_.load(std::memory_order_acquire);
  }
  bool syncLogSnapshot(uint64_t &last_seen_version,
                       std::vector<FeedbackLogEntry> &out) const;
  [[nodiscard]] size_t logEntryCount() const noexcept {
    return log_entry_count_.load(std::memory_order_acquire);
  }
  [[nodiscard]] size_t unreadWarningCount() const noexcept {
    return unread_warning_count_.load(std::memory_order_acquire);
  }
  [[nodiscard]] size_t unreadErrorCount() const noexcept {
    return unread_error_count_.load(std::memory_order_acquire);
  }
  void markLogRead();
  void clearLog();

private:
  struct QueuedModal {
    uint64_t id = 0;
    ModalKind kind = ModalKind::Alert;
    Core::UserFeedback::ModalPriority priority =
        Core::UserFeedback::ModalPriority::Normal;
    std::shared_ptr<const ModalSnapshot> snapshot;
    std::optional<uint64_t> scope_session_id;
    std::optional<Core::ScopedOwnerToken> owner_token;
    std::vector<std::function<void()>> option_callbacks;
    std::function<void()> on_escape;

    [[nodiscard]] bool isExpired() const noexcept {
      return owner_token.has_value() && !owner_token->isAlive();
    }
  };

  struct StatusState {
    ActiveStatusBanner banner;
    std::chrono::milliseconds ttl{0};
    std::optional<std::chrono::steady_clock::time_point> expires_at;
  };

  struct LogRecord {
    FeedbackLogEntry entry;
    size_t unread_warning_weight = 0u;
    size_t unread_error_weight = 0u;
  };

  void setShowLoadWarningsDialog(bool show);
  void setStatusBannerLocked(Core::UserFeedback::StatusNotice notice);
  void enqueueModalLocked(QueuedModal item,
                          Core::UserFeedback::ModalPriority priority);
  void appendLogLocked(Core::UserFeedback::Severity severity,
                       std::string source, std::string summary,
                       std::vector<std::string> details,
                       size_t warning_weight);
  void pruneExpiredFrontLocked();

  mutable std::mutex mutex_;
  FeedbackServiceCallbacks callbacks_;
  std::atomic<bool> show_load_warnings_dialog_{true};

  std::deque<QueuedModal> modals_;
  uint64_t next_modal_id_ = 1u;
  uint64_t active_modal_id_ = 0u;

  std::optional<StatusState> status_state_;
  std::optional<std::chrono::steady_clock::time_point> last_tick_time_;
  std::atomic<uint64_t> status_version_{1u};

  boost::circular_buffer<LogRecord> log_{kMaxLogEntries};
  uint64_t next_log_id_ = 1u;
  std::atomic<uint64_t> log_version_{1u};
  std::atomic<size_t> log_entry_count_{0u};
  std::atomic<size_t> unread_warning_count_{0u};
  std::atomic<size_t> unread_error_count_{0u};
};

} // namespace MapEditor::Services::UserFeedback
