#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Core::UserFeedback {

[[nodiscard]] inline std::function<void()>
guardWithOwnerToken(std::optional<Core::ScopedOwnerToken> owner_token,
                    std::function<void()> callback) {
  if (!callback) {
    return {};
  }
  if (!owner_token.has_value()) {
    return callback;
  }
  return [tok = *owner_token, fn = std::move(callback)]() mutable {
    if (tok.isAlive()) {
      fn();
    }
  };
}

inline void postStatusOrLog(
    IFeedbackSink *sink, Severity severity, std::string_view source,
    std::string summary, bool show_notifications = true,
    std::chrono::milliseconds ttl = StatusNotice::kDefaultTtl,
    bool record_in_log = false) {
  if (!show_notifications) {
    return;
  }
  if (sink) {
    sink->postStatus(StatusNotice{
        .severity = severity,
        .summary = std::move(summary),
        .source = std::string(source),
        .ttl = ttl,
        .record_in_log = record_in_log,
    });
    return;
  }
  switch (severity) {
  case Severity::Error:
    spdlog::error("[{}] {}", source, summary);
    break;
  case Severity::Warning:
    spdlog::warn("[{}] {}", source, summary);
    break;
  case Severity::Info:
  case Severity::Success:
    spdlog::info("[{}] {}", source, summary);
    break;
  }
}

inline void postAlertOrLog(
    IFeedbackSink *sink, Severity severity, std::string_view source,
    std::string title, std::string message,
    std::vector<std::string> details = {},
    ModalPriority priority = ModalPriority::Normal,
    std::optional<uint64_t> scope_session_id = std::nullopt) {
  if (sink) {
    sink->postAlert(AlertRequest{
        .severity = severity,
        .priority = priority,
        .title = std::move(title),
        .summary = std::move(message),
        .details = std::move(details),
        .source = std::string(source),
        .scope_session_id = scope_session_id,
    });
    return;
  }
  switch (severity) {
  case Severity::Error:
    spdlog::error("[{}] {}: {}", source, title, message);
    break;
  case Severity::Warning:
    spdlog::warn("[{}] {}: {}", source, title, message);
    break;
  case Severity::Info:
  case Severity::Success:
    spdlog::info("[{}] {}: {}", source, title, message);
    break;
  }
}

struct ConfirmChoiceSpec {
  Severity severity = Severity::Warning;
  ModalPriority priority = ModalPriority::Normal;
  std::string title;
  std::string subtitle;
  std::string message;
  std::vector<std::string> details;
  std::string source;
  std::optional<uint64_t> scope_session_id;
  std::optional<Core::ScopedOwnerToken> owner_token;

  std::string confirm_label = "Confirm";
  std::string confirm_icon;
  std::string confirm_tooltip;
  ButtonEmphasis confirm_emphasis = ButtonEmphasis::DestructiveAccent;
  std::function<void()> on_confirm;

  std::string cancel_label = "Cancel";
  std::string cancel_icon;
  std::string cancel_tooltip;
  std::function<void()> on_cancel;
};

inline void requestConfirmChoice(IFeedbackSink &sink, ConfirmChoiceSpec spec) {
  ChoiceRequest req{};
  req.severity = spec.severity;
  req.priority = spec.priority;
  req.title = std::move(spec.title);
  req.subtitle = std::move(spec.subtitle);
  req.message = std::move(spec.message);
  req.details = std::move(spec.details);
  req.source = std::move(spec.source);
  req.scope_session_id = spec.scope_session_id;
  req.owner_token = spec.owner_token;

  req.options.push_back(ChoiceOption{
      .label = std::move(spec.confirm_label),
      .icon = std::move(spec.confirm_icon),
      .tooltip = std::move(spec.confirm_tooltip),
      .emphasis = spec.confirm_emphasis,
      .on_selected =
          guardWithOwnerToken(spec.owner_token, std::move(spec.on_confirm)),
  });
  auto cancel_cb =
      guardWithOwnerToken(spec.owner_token, std::move(spec.on_cancel));
  req.options.push_back(ChoiceOption{
      .label = std::move(spec.cancel_label),
      .icon = std::move(spec.cancel_icon),
      .tooltip = std::move(spec.cancel_tooltip),
      .emphasis = ButtonEmphasis::SubtleDismiss,
      .on_selected = cancel_cb,
  });
  req.on_escape = std::move(cancel_cb);
  sink.requestChoice(std::move(req));
}

} // namespace MapEditor::Core::UserFeedback
