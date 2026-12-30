#include "Services/Feedback/FeedbackService.h"

#include "Services/Feedback/LoadWarningsLogWriter.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include <string_view>
#include <utility>

namespace MapEditor::Services::UserFeedback {

namespace {

using Core::UserFeedback::AlertRequest;
using Core::UserFeedback::ChoiceRequest;
using Core::UserFeedback::ModalPriority;
using Core::UserFeedback::Severity;
using Core::UserFeedback::StatusNotice;
using Core::UserFeedback::WarningsReportRequest;

void logToSpdlog(Severity severity, std::string_view source,
                 std::string_view message) {
  const std::string_view tag = source.empty() ? std::string_view("Feedback") : source;
  switch (severity) {
  case Severity::Info:
  case Severity::Success:
    spdlog::info("[{}] {}", tag, message);
    break;
  case Severity::Warning:
    spdlog::warn("[{}] {}", tag, message);
    break;
  case Severity::Error:
    spdlog::error("[{}] {}", tag, message);
    break;
  }
}

[[nodiscard]] constexpr uint8_t severityRank(Severity severity) noexcept {
  return static_cast<uint8_t>(severity);
}

[[nodiscard]] constexpr bool isWarningOrError(Severity severity) noexcept {
  return severity == Severity::Warning || severity == Severity::Error;
}

[[nodiscard]] constexpr std::chrono::milliseconds
resolveStatusTtl(const StatusNotice &notice) noexcept {
  if (notice.ttl.has_value()) {
    return *notice.ttl;
  }
  return notice.severity == Severity::Warning ? StatusNotice::kDefaultWarningTtl
                                              : StatusNotice::kDefaultTtl;
}

} // namespace

FeedbackService::FeedbackService() = default;

FeedbackService::FeedbackService(FeedbackServiceCallbacks callbacks)
    : callbacks_(std::move(callbacks)) {
  if (callbacks_.should_show_load_warnings_dialog) {
    show_load_warnings_dialog_.store(
        callbacks_.should_show_load_warnings_dialog(),
        std::memory_order_release);
  }
}

void FeedbackService::setCallbacks(FeedbackServiceCallbacks callbacks) {
  std::function<bool()> initial_getter;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    callbacks_ = std::move(callbacks);
    initial_getter = callbacks_.should_show_load_warnings_dialog;
  }
  if (initial_getter) {
    show_load_warnings_dialog_.store(initial_getter(),
                                     std::memory_order_release);
  }
}

void FeedbackService::setShowLoadWarningsDialogPreference(bool show) noexcept {
  show_load_warnings_dialog_.store(show, std::memory_order_release);
}

bool FeedbackService::showLoadWarningsDialog() const noexcept {
  return show_load_warnings_dialog_.load(std::memory_order_acquire);
}

void FeedbackService::setShowLoadWarningsDialog(bool show) {
  show_load_warnings_dialog_.store(show, std::memory_order_release);
  std::function<void(bool)> setter;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    setter = callbacks_.set_show_load_warnings_dialog;
  }
  if (setter) {
    setter(show);
  }
}

void FeedbackService::postStatus(StatusNotice notice) {
  if (notice.summary.empty()) {
    return;
  }
  logToSpdlog(notice.severity, notice.source, notice.summary);

  std::lock_guard<std::mutex> lock(mutex_);
  const bool should_log = notice.record_in_log.has_value()
                              ? *notice.record_in_log
                              : isWarningOrError(notice.severity);
  if (should_log) {
    appendLogLocked(notice.severity, notice.source, notice.summary, {},
                    isWarningOrError(notice.severity) ? 1u : 0u);
  }
  setStatusBannerLocked(std::move(notice));
}

void FeedbackService::setStatusBannerLocked(StatusNotice notice) {
  if (notice.summary.empty()) {
    return;
  }

  // Higher severity preempts lower; equal-or-higher replaces current banner.
  if (status_state_.has_value()) {
    const bool incoming_lower =
        severityRank(notice.severity) <
        severityRank(status_state_->banner.severity);
    if (incoming_lower) {
      return;
    }
  }

  const std::chrono::milliseconds effective_ttl = resolveStatusTtl(notice);
  StatusState next{};
  next.banner.severity = notice.severity;
  next.banner.summary = std::move(notice.summary);
  next.banner.source = std::move(notice.source);
  next.banner.persistent = (effective_ttl <= std::chrono::milliseconds::zero());
  next.ttl = effective_ttl;
  if (!next.banner.persistent && last_tick_time_.has_value()) {
    next.expires_at = *last_tick_time_ + next.ttl;
  }
  status_state_ = std::move(next);
  status_version_.fetch_add(1u, std::memory_order_release);
}

void FeedbackService::postAlert(AlertRequest request) {
  const std::string log_msg =
      request.title.empty()
          ? request.summary
          : (request.summary.empty()
                 ? request.title
                 : std::format("{}: {}", request.title, request.summary));
  logToSpdlog(request.severity, request.source, log_msg);

  std::lock_guard<std::mutex> lock(mutex_);
  appendLogLocked(request.severity, request.source, log_msg, request.details,
                  isWarningOrError(request.severity) ? 1u : 0u);

  const uint64_t id = next_modal_id_++;
  auto snap = std::make_shared<ModalSnapshot>();
  snap->id = id;
  snap->kind = ModalKind::Alert;
  snap->severity = request.severity;
  snap->title = request.title.empty() ? std::string("Notice") : std::move(request.title);
  snap->message = std::move(request.summary);
  snap->details = std::move(request.details);
  snap->source = std::move(request.source);
  snap->ok_label =
      request.ok_label.empty() ? std::string("OK") : std::move(request.ok_label);
  snap->allow_copy = request.allow_copy;

  QueuedModal item{};
  item.id = id;
  item.kind = ModalKind::Alert;
  item.snapshot = std::move(snap);
  item.scope_session_id = request.scope_session_id;
  enqueueModalLocked(std::move(item), request.priority);
}

void FeedbackService::requestChoice(ChoiceRequest request) {
  if (request.owner_token.has_value() && !request.owner_token->isAlive()) {
    spdlog::debug("[{}] Dropped expired choice request '{}'",
                  request.source.empty() ? "Feedback" : request.source,
                  request.title);
    return;
  }

  const std::string log_msg =
      request.title.empty()
          ? request.message
          : (request.message.empty()
                 ? request.title
                 : std::format("{}: {}", request.title, request.message));
  logToSpdlog(request.severity, request.source, log_msg);

  std::lock_guard<std::mutex> lock(mutex_);
  const uint64_t id = next_modal_id_++;
  auto snap = std::make_shared<ModalSnapshot>();
  snap->id = id;
  snap->kind = ModalKind::Choice;
  snap->severity = request.severity;
  snap->title =
      request.title.empty() ? std::string("Confirm") : std::move(request.title);
  snap->subtitle = std::move(request.subtitle);
  snap->message = std::move(request.message);
  snap->details = std::move(request.details);
  snap->source = std::move(request.source);

  QueuedModal item{};
  item.id = id;
  item.kind = ModalKind::Choice;
  item.scope_session_id = request.scope_session_id;
  item.owner_token = request.owner_token;
  item.on_escape = std::move(request.on_escape);
  snap->options.reserve(request.options.size());
  item.option_callbacks.reserve(request.options.size());
  for (auto &opt : request.options) {
    ChoiceOptionSnapshot opt_snap{};
    opt_snap.label = std::move(opt.label);
    opt_snap.icon = std::move(opt.icon);
    opt_snap.tooltip = std::move(opt.tooltip);
    opt_snap.emphasis = opt.emphasis;
    snap->options.push_back(std::move(opt_snap));
    item.option_callbacks.push_back(std::move(opt.on_selected));
  }
  item.snapshot = std::move(snap);
  enqueueModalLocked(std::move(item), request.priority);
}

void FeedbackService::postWarnings(WarningsReportRequest request) {
  if (request.warnings.empty()) {
    return;
  }

  const std::string title = request.title.empty()
                                ? std::string("Map Loader Warnings")
                                : request.title;
  const std::string log_summary =
      request.summary.empty()
          ? std::format("{} ({} warning{})", title, request.warnings.size(),
                        request.warnings.size() == 1u ? "" : "s")
          : request.summary;
  logToSpdlog(Severity::Warning, request.source, log_summary);

  {
    std::lock_guard<std::mutex> lock(mutex_);
    appendLogLocked(Severity::Warning, request.source, log_summary,
                    request.warnings, request.warnings.size());
  }

  const bool should_show = showLoadWarningsDialog();
  if (request.respect_suppress_preference && !should_show) {
    std::function<std::vector<std::filesystem::path>()> paths_getter;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      paths_getter = callbacks_.get_warnings_log_paths;
    }
    const std::vector<std::filesystem::path> candidate_paths =
        paths_getter ? paths_getter() : std::vector<std::filesystem::path>{};

    const auto write_res = LoadWarningsLogWriter::append(
        candidate_paths, title, request.warnings,
        LoadWarningsLogWriter::kMaxLogBytes);
    if (write_res.status == LoadWarningsLogWriter::WriteStatus::Written) {
      StatusNotice notice{};
      notice.severity = Severity::Warning;
      notice.source = request.source;
      notice.summary = std::format(
          "{} warning{} logged to {}", request.warnings.size(),
          request.warnings.size() == 1u ? "" : "s",
          Utils::fromUtf8Path(write_res.path.filename()));
      notice.record_in_log = false;
      // Avoid duplicating unread warning count since warnings were already
      // logged above; only update the transient status banner.
      std::lock_guard<std::mutex> lock(mutex_);
      setStatusBannerLocked(std::move(notice));
      return;
    }

    spdlog::error("[{}] Failed to write load-warnings.log: {}",
                  request.source.empty() ? "LoadWarnings" : request.source,
                  write_res.error);
    if (!request.summary.empty()) {
      request.summary += "\n";
    }
    request.summary += std::format(
        "Failed to write load-warnings.log ({}). Showing warnings here so none are lost.",
        write_res.error);
    request.respect_suppress_preference = false;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  const uint64_t id = next_modal_id_++;
  auto snap = std::make_shared<ModalSnapshot>();
  snap->id = id;
  snap->kind = ModalKind::Warnings;
  snap->severity = Severity::Warning;
  snap->title = title;
  snap->message = std::move(request.summary);
  snap->details = std::move(request.warnings);
  snap->source = std::move(request.source);
  snap->respect_suppress_preference = request.respect_suppress_preference;

  QueuedModal item{};
  item.id = id;
  item.kind = ModalKind::Warnings;
  item.snapshot = std::move(snap);
  item.scope_session_id = request.scope_session_id;
  enqueueModalLocked(std::move(item), request.priority);
}

void FeedbackService::cancelForSession(uint64_t session_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = std::remove_if(
      modals_.begin(), modals_.end(), [session_id](const QueuedModal &item) {
        return item.scope_session_id.has_value() &&
               *item.scope_session_id == session_id;
      });
  modals_.erase(it, modals_.end());
  if (active_modal_id_ != 0u &&
      (modals_.empty() || modals_.front().id != active_modal_id_)) {
    active_modal_id_ = 0u;
  }
}

void FeedbackService::cancelAllPendingModals() {
  std::lock_guard<std::mutex> lock(mutex_);
  modals_.clear();
  active_modal_id_ = 0u;
}

std::shared_ptr<const ModalSnapshot> FeedbackService::frontModal() {
  std::lock_guard<std::mutex> lock(mutex_);
  pruneExpiredFrontLocked();
  if (modals_.empty()) {
    active_modal_id_ = 0u;
    return nullptr;
  }
  active_modal_id_ = modals_.front().id;
  return modals_.front().snapshot;
}

size_t FeedbackService::pendingModalCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t count = 0u;
  for (const auto &item : modals_) {
    if (!item.isExpired()) {
      ++count;
    }
  }
  return count;
}

bool FeedbackService::hasPendingModals() const {
  return pendingModalCount() > 0u;
}

bool FeedbackService::resolveFrontAlert(uint64_t expected_modal_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  pruneExpiredFrontLocked();
  if (modals_.empty()) {
    return false;
  }
  const QueuedModal &front = modals_.front();
  if (front.kind != ModalKind::Alert) {
    return false;
  }
  if (expected_modal_id != 0u && front.id != expected_modal_id) {
    return false;
  }
  if (active_modal_id_ == front.id) {
    active_modal_id_ = 0u;
  }
  modals_.pop_front();
  return true;
}

bool FeedbackService::resolveFrontChoice(size_t option_idx,
                                         uint64_t expected_modal_id) {
  QueuedModal popped{};
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pruneExpiredFrontLocked();
    if (modals_.empty()) {
      return false;
    }
    const QueuedModal &front = modals_.front();
    if (front.kind != ModalKind::Choice) {
      return false;
    }
    if (expected_modal_id != 0u && front.id != expected_modal_id) {
      return false;
    }
    if (option_idx >= front.option_callbacks.size()) {
      return false;
    }
    if (active_modal_id_ == front.id) {
      active_modal_id_ = 0u;
    }
    popped = std::move(modals_.front());
    modals_.pop_front();
  }

  // Mutex released before invoking callback (re-entrant chaining is deadlock-free).
  if (popped.isExpired()) {
    return false;
  }
  if (auto &cb = popped.option_callbacks[option_idx]) {
    cb();
  }
  return true;
}

bool FeedbackService::escapeFrontModal(uint64_t expected_modal_id) {
  QueuedModal popped{};
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pruneExpiredFrontLocked();
    if (modals_.empty()) {
      return false;
    }
    const QueuedModal &front = modals_.front();
    if (expected_modal_id != 0u && front.id != expected_modal_id) {
      return false;
    }
    if (active_modal_id_ == front.id) {
      active_modal_id_ = 0u;
    }
    popped = std::move(modals_.front());
    modals_.pop_front();
  }

  if (popped.isExpired()) {
    return false;
  }
  if (popped.kind == ModalKind::Choice && popped.on_escape) {
    popped.on_escape();
  }
  return true;
}

bool FeedbackService::resolveFrontWarnings(bool suppress_future,
                                           uint64_t expected_modal_id) {
  bool should_apply_suppress = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pruneExpiredFrontLocked();
    if (modals_.empty()) {
      return false;
    }
    const QueuedModal &front = modals_.front();
    if (front.kind != ModalKind::Warnings) {
      return false;
    }
    if (expected_modal_id != 0u && front.id != expected_modal_id) {
      return false;
    }
    should_apply_suppress =
        suppress_future && front.snapshot &&
        front.snapshot->respect_suppress_preference;
    if (active_modal_id_ == front.id) {
      active_modal_id_ = 0u;
    }
    modals_.pop_front();
  }

  if (should_apply_suppress) {
    setShowLoadWarningsDialog(false);
  }
  return true;
}

void FeedbackService::tick(std::chrono::steady_clock::time_point now) {
  std::lock_guard<std::mutex> lock(mutex_);
  last_tick_time_ = now;
  if (!status_state_.has_value() || status_state_->banner.persistent) {
    return;
  }
  if (!status_state_->expires_at.has_value()) {
    status_state_->expires_at = now + status_state_->ttl;
    return;
  }
  if (now >= *status_state_->expires_at) {
    status_state_.reset();
    status_version_.fetch_add(1u, std::memory_order_release);
  }
}

void FeedbackService::clearStatus() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (status_state_.has_value()) {
    status_state_.reset();
    status_version_.fetch_add(1u, std::memory_order_release);
  }
}

std::optional<ActiveStatusBanner> FeedbackService::activeStatus() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!status_state_.has_value()) {
    return std::nullopt;
  }
  return status_state_->banner;
}

bool FeedbackService::syncStatusSnapshot(
    uint64_t &last_seen_version, std::optional<ActiveStatusBanner> &out) const {
  const uint64_t current_version =
      status_version_.load(std::memory_order_acquire);
  if (current_version == last_seen_version) {
    return false;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  last_seen_version = status_version_.load(std::memory_order_acquire);
  if (status_state_.has_value()) {
    out = status_state_->banner;
  } else {
    out.reset();
  }
  return true;
}

std::vector<FeedbackLogEntry> FeedbackService::snapshotLog() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<FeedbackLogEntry> out;
  out.reserve(log_.size());
  for (const LogRecord &rec : log_) {
    out.push_back(rec.entry);
  }
  return out;
}

bool FeedbackService::syncLogSnapshot(
    uint64_t &last_seen_version, std::vector<FeedbackLogEntry> &out) const {
  const uint64_t current_version =
      log_version_.load(std::memory_order_acquire);
  if (current_version == last_seen_version) {
    return false;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  last_seen_version = log_version_.load(std::memory_order_acquire);
  out.clear();
  out.reserve(log_.size());
  for (const LogRecord &rec : log_) {
    out.push_back(rec.entry);
  }
  return true;
}

void FeedbackService::markLogRead() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (LogRecord &rec : log_) {
    rec.unread_warning_weight = 0u;
    rec.unread_error_weight = 0u;
  }
  unread_warning_count_.store(0u, std::memory_order_release);
  unread_error_count_.store(0u, std::memory_order_release);
}

void FeedbackService::clearLog() {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool had_entries = !log_.empty();
  log_.clear();
  log_entry_count_.store(0u, std::memory_order_release);
  unread_warning_count_.store(0u, std::memory_order_release);
  unread_error_count_.store(0u, std::memory_order_release);
  if (had_entries) {
    log_version_.fetch_add(1u, std::memory_order_release);
  }
}

void FeedbackService::enqueueModalLocked(QueuedModal item,
                                         ModalPriority priority) {
  pruneExpiredFrontLocked();
  item.priority = priority;
  if (priority == ModalPriority::Front) {
    auto insert_pos = modals_.begin();
    if (insert_pos != modals_.end() && insert_pos->id == active_modal_id_) {
      ++insert_pos;
    }
    while (insert_pos != modals_.end() &&
           insert_pos->priority == ModalPriority::Front) {
      ++insert_pos;
    }
    modals_.insert(insert_pos, std::move(item));
  } else {
    modals_.push_back(std::move(item));
  }
}

void FeedbackService::appendLogLocked(Severity severity, std::string source,
                                      std::string summary,
                                      std::vector<std::string> details,
                                      size_t warning_weight) {
  if (log_.full()) {
    const size_t evicted_unread_w = log_.front().unread_warning_weight;
    if (evicted_unread_w > 0u) {
      const size_t current =
          unread_warning_count_.load(std::memory_order_relaxed);
      unread_warning_count_.store(
          current > evicted_unread_w ? (current - evicted_unread_w) : 0u,
          std::memory_order_release);
    }
    const size_t evicted_unread_e = log_.front().unread_error_weight;
    if (evicted_unread_e > 0u) {
      const size_t current =
          unread_error_count_.load(std::memory_order_relaxed);
      unread_error_count_.store(
          current > evicted_unread_e ? (current - evicted_unread_e) : 0u,
          std::memory_order_release);
    }
  }

  LogRecord rec{};
  rec.entry.id = next_log_id_++;
  rec.entry.timestamp = std::chrono::system_clock::now();
  rec.entry.severity = severity;
  rec.entry.source = std::move(source);
  rec.entry.summary = std::move(summary);
  rec.entry.details = std::move(details);
  const size_t err_weight =
      (severity == Severity::Error && warning_weight > 0u) ? warning_weight
                                                           : 0u;
  rec.unread_warning_weight = warning_weight;
  rec.unread_error_weight = err_weight;
  log_.push_back(std::move(rec));
  log_entry_count_.store(log_.size(), std::memory_order_release);
  if (warning_weight > 0u) {
    unread_warning_count_.fetch_add(warning_weight, std::memory_order_acq_rel);
  }
  if (err_weight > 0u) {
    unread_error_count_.fetch_add(err_weight, std::memory_order_acq_rel);
  }
  log_version_.fetch_add(1u, std::memory_order_release);
}

void FeedbackService::pruneExpiredFrontLocked() {
  while (!modals_.empty() && modals_.front().isExpired()) {
    if (active_modal_id_ == modals_.front().id) {
      active_modal_id_ = 0u;
    }
    modals_.pop_front();
  }
}

} // namespace MapEditor::Services::UserFeedback
