#pragma once

#include "Core/Feedback/IFeedbackSink.h"

#include <atomic>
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
  std::string ok_label = "OK";
  bool allow_copy = true;
  bool allow_suppress = false;
  std::vector<ChoiceOptionSnapshot> options;
};

struct ActiveStatusBanner {
  Core::UserFeedback::Severity severity = Core::UserFeedback::Severity::Info;
  std::string summary;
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
  FeedbackService() = default;
  ~FeedbackService() override = default;

  FeedbackService(const FeedbackService &) = delete;
  FeedbackService &operator=(const FeedbackService &) = delete;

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
  [[nodiscard]] size_t pendingModalCount() const;
  [[nodiscard]] bool hasPendingModals() const;

  bool resolveFrontAlert(uint64_t expected_modal_id = 0);
  bool resolveFrontChoice(size_t option_idx, uint64_t expected_modal_id = 0);
  bool escapeFrontModal(uint64_t expected_modal_id = 0);
  bool resolveFrontWarnings(uint64_t expected_modal_id = 0,
                            bool suppress_future = false);

  // Load warnings suppression & log-file fallback (RME Redux parity)
  void setShowLoadWarningsDialog(bool show) noexcept {
    show_load_warnings_dialog_.store(show, std::memory_order_release);
  }
  [[nodiscard]] bool showLoadWarningsDialog() const noexcept {
    return show_load_warnings_dialog_.load(std::memory_order_acquire);
  }
  void setLoadWarningsLogPaths(std::vector<std::filesystem::path> paths);
  void setOnLoadWarningsSuppressed(std::function<void()> callback);

  // Transient status banner lifecycle & zero-alloc polling
  void tick(std::chrono::steady_clock::time_point now);
  void clearStatus();
  [[nodiscard]] std::optional<ActiveStatusBanner> activeStatus() const;
  bool syncStatusSnapshot(uint64_t &last_seen_version,
                          std::optional<ActiveStatusBanner> &out) const;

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
    std::chrono::milliseconds ttl{Core::UserFeedback::StatusNotice::kDefaultTtl};
    std::optional<std::chrono::steady_clock::time_point> expires_at;
  };

  void enqueueModalLocked(QueuedModal item,
                          Core::UserFeedback::ModalPriority priority);
  void pruneExpiredFrontLocked();

  mutable std::mutex mutex_;
  // Serializes load-warnings.log rotation/appends without blocking mutex_.
  std::mutex load_warnings_log_mutex_;

  std::deque<QueuedModal> modals_;
  uint64_t next_modal_id_ = 1u;
  uint64_t active_modal_id_ = 0u;

  std::optional<StatusState> status_state_;
  std::optional<std::chrono::steady_clock::time_point> last_tick_time_;
  std::atomic<uint64_t> status_version_{1u};

  std::atomic<bool> show_load_warnings_dialog_{true};
  std::vector<std::filesystem::path> load_warnings_log_paths_;
  std::function<void()> on_load_warnings_suppressed_;
};

} // namespace MapEditor::Services::UserFeedback
