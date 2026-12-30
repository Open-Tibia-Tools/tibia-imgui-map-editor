#pragma once

#include "Core/ScopedOwnerToken.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Core::UserFeedback {

using FeedbackOwnerToken = Core::ScopedOwnerToken;
using ScopedFeedbackOwner = Core::ScopedOwner;

enum class Severity : uint8_t {
  Info = 0,
  Success = 1,
  Warning = 2,
  Error = 3,
};

enum class ButtonEmphasis : uint8_t {
  PrimaryAccent,
  DestructiveAccent,
  SecondaryNeutral,
  SubtleDismiss,
};

// Front chains multi-step flows ahead of queued Normal modals without FIFO
// hijacking.
enum class ModalPriority : uint8_t {
  Normal,
  Front,
};

struct StatusNotice {
  static constexpr std::chrono::milliseconds kDefaultTtl{4000};
  static constexpr std::chrono::milliseconds kDefaultWarningTtl{8000};

  Severity severity = Severity::Info;
  std::string summary;                     // Single-line ASCII-safe text
  std::string source;                      // Subsystem tag ("MapSave", "ImportMap")
  // std::nullopt -> 8000ms for Warning, 4000ms otherwise; <= 0ms = persistent.
  std::optional<std::chrono::milliseconds> ttl = std::nullopt;
  // std::nullopt -> true for Warning/Error, false otherwise; explicit false suppresses log entry.
  std::optional<bool> record_in_log = std::nullopt;
};

struct ChoiceOption {
  std::string label;                       // Concrete verb ("Save", "Overwrite Disk File")
  std::string icon;                        // Optional ICON_FA_* prefix
  std::string tooltip;
  ButtonEmphasis emphasis = ButtonEmphasis::SecondaryNeutral;
  std::function<void()> on_selected;       // Direct per-option handler
};

struct AlertRequest {
  Severity severity = Severity::Error;
  ModalPriority priority = ModalPriority::Normal;
  std::string title;
  std::string summary;
  std::vector<std::string> details;        // Optional multi-line scrollable diagnostics
  std::string source;
  std::string ok_label = "OK";
  bool allow_copy = true;
  std::optional<uint64_t> scope_session_id; // std::nullopt = app-scoped
};

struct ChoiceRequest {
  Severity severity = Severity::Warning;
  ModalPriority priority = ModalPriority::Normal;
  std::string title;
  std::string subtitle;                    // Optional step caption (e.g. "Map 1 of 3")
  std::string message;
  std::vector<std::string> details;        // Optional bullet/path list (scrollable if long)
  std::vector<ChoiceOption> options;       // Pattern A L->R; escape button placed last on right
  std::function<void()> on_escape;         // Invoked on Esc / dismiss
  std::string source;
  std::optional<uint64_t> scope_session_id;
  std::optional<Core::ScopedOwnerToken> owner_token; // Dropped safely if expired
};

struct WarningsReportRequest {
  ModalPriority priority = ModalPriority::Normal;
  std::string title = "Map Loader Warnings";
  std::string summary;
  std::vector<std::string> warnings;
  std::string source;
  bool respect_suppress_preference = true; // True honors showLoadWarningsDialog -> log file
  std::optional<uint64_t> scope_session_id;
};

/**
 * Single declarative sink for user-facing status notices, error/info alerts,
 * multi-button confirmations, and load/save warning reports.
 * Implementations must be safe to call from any thread; UI resolution callbacks
 * execute on the main thread outside any internal lock.
 */
class IFeedbackSink {
public:
  virtual ~IFeedbackSink() = default;

  virtual void postStatus(StatusNotice notice) = 0;
  virtual void postAlert(AlertRequest request) = 0;
  virtual void requestChoice(ChoiceRequest request) = 0;
  virtual void postWarnings(WarningsReportRequest request) = 0;
  virtual void cancelForSession(uint64_t session_id) = 0;
};

} // namespace MapEditor::Core::UserFeedback
