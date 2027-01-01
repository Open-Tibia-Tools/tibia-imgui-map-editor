#include "Services/Feedback/FeedbackService.h"
#include "Services/Feedback/LoadWarningsLog.h"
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
  const std::string_view tag =
      source.empty() ? std::string_view("Feedback") : source;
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

} // namespace

void FeedbackService::postStatus(StatusNotice notice) {
  if (notice.summary.empty()) {
    return;
  }
  logToSpdlog(notice.severity, notice.source, notice.summary);

  const std::chrono::milliseconds effective_ttl =
      std::max(std::chrono::milliseconds{1}, notice.ttl);
  std::lock_guard<std::mutex> lock(mutex_);
  StatusState next{};
  next.banner.severity = notice.severity;
  next.banner.summary = std::move(notice.summary);
  next.ttl = effective_ttl;
  if (last_tick_time_.has_value()) {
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
  const uint64_t id = next_modal_id_++;
  auto snap = std::make_shared<ModalSnapshot>();
  snap->id = id;
  snap->kind = ModalKind::Alert;
  snap->severity = request.severity;
  snap->title =
      request.title.empty() ? std::string("Notice") : std::move(request.title);
  snap->message = std::move(request.summary);
  snap->details = std::move(request.details);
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

void FeedbackService::setLoadWarningsLogPaths(
    std::vector<std::filesystem::path> paths) {
  std::lock_guard<std::mutex> lock(mutex_);
  load_warnings_log_paths_ = std::move(paths);
}

void FeedbackService::setOnLoadWarningsSuppressed(
    std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  on_load_warnings_suppressed_ = std::move(callback);
}

void FeedbackService::postWarnings(WarningsReportRequest request) {
  if (splitNonEmptyWarningLines(request.warnings).empty()) {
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

  bool allow_suppress = request.allow_suppress;
  if (request.allow_suppress &&
      !show_load_warnings_dialog_.load(std::memory_order_acquire)) {
    std::vector<std::filesystem::path> log_paths;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      log_paths = load_warnings_log_paths_;
    }
    LoadWarningsLogResult log_res;
    {
      std::lock_guard<std::mutex> io_lock(load_warnings_log_mutex_);
      log_res = tryAppendLoadWarnings(log_paths, formatCurrentLocalTimestamp(),
                                      title, request.summary, request.warnings);
    }
    if (log_res.status == LoadWarningsLogStatus::Written) {
      spdlog::warn("[{}] {}: {} warning line(s) written to {}",
                   request.source.empty() ? "Feedback" : request.source, title,
                   log_res.line_count, Utils::fromUtf8Path(log_res.path));
      return;
    }
    if (log_res.status == LoadWarningsLogStatus::Empty) {
      return;
    }
    spdlog::error(
        "[{}] Could not write load warnings to {}, showing dialog instead",
        request.source.empty() ? "Feedback" : request.source,
        Utils::fromUtf8Path(log_res.path));
    allow_suppress = false;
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
  snap->allow_suppress = allow_suppress;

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

bool FeedbackService::resolveFrontWarnings(uint64_t expected_modal_id,
                                           bool suppress_future) {
  std::function<void()> on_suppressed;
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
    if (suppress_future && front.snapshot && front.snapshot->allow_suppress) {
      show_load_warnings_dialog_.store(false, std::memory_order_release);
      on_suppressed = on_load_warnings_suppressed_;
    }
    if (active_modal_id_ == front.id) {
      active_modal_id_ = 0u;
    }
    modals_.pop_front();
  }
  if (on_suppressed) {
    on_suppressed();
  }
  return true;
}

void FeedbackService::tick(std::chrono::steady_clock::time_point now) {
  std::lock_guard<std::mutex> lock(mutex_);
  last_tick_time_ = now;
  if (!status_state_.has_value()) {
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

void FeedbackService::pruneExpiredFrontLocked() {
  while (!modals_.empty() && modals_.front().isExpired()) {
    if (active_modal_id_ == modals_.front().id) {
      active_modal_id_ = 0u;
    }
    modals_.pop_front();
  }
}

} // namespace MapEditor::Services::UserFeedback
