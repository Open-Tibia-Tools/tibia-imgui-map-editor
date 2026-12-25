#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Core {

enum class NotificationLevel : uint8_t {
  Info,
  Success,
  Warning,
  Error,
};

/**
 * Narrow UI-facing notification sink interface.
 * Lives in Core/ so UI/ views can emit user feedback without depending on
 * Presentation/ (NotificationHelper / ImGuiNotify).
 */
class INotificationSink {
public:
  static constexpr int kDefaultInfoDurationMs = 2000;
  static constexpr int kDefaultSuccessDurationMs = 3000;
  static constexpr int kDefaultWarningDurationMs = 3000;
  static constexpr int kDefaultErrorDurationMs = 5000;

  virtual ~INotificationSink() = default;

  virtual void notify(NotificationLevel level, std::string_view message,
                      int duration_ms) = 0;

  void notifyInfo(std::string_view message,
                  int duration_ms = kDefaultInfoDurationMs) {
    notify(NotificationLevel::Info, message, duration_ms);
  }
  void notifySuccess(std::string_view message,
                     int duration_ms = kDefaultSuccessDurationMs) {
    notify(NotificationLevel::Success, message, duration_ms);
  }
  void notifyWarning(std::string_view message,
                     int duration_ms = kDefaultWarningDurationMs) {
    notify(NotificationLevel::Warning, message, duration_ms);
  }
  void notifyError(std::string_view message,
                   int duration_ms = kDefaultErrorDurationMs) {
    notify(NotificationLevel::Error, message, duration_ms);
  }

protected:
  INotificationSink() = default;
  INotificationSink(const INotificationSink &) = default;
  INotificationSink &operator=(const INotificationSink &) = default;
  INotificationSink(INotificationSink &&) = default;
  INotificationSink &operator=(INotificationSink &&) = default;
};

/**
 * No-op notification sink for headless tests or standalone views.
 */
class NullNotificationSink final : public INotificationSink {
public:
  void notify(NotificationLevel, std::string_view, int) override {}
};

inline void notifyInfo(
    INotificationSink *sink, std::string_view message,
    int duration_ms = INotificationSink::kDefaultInfoDurationMs) {
  if (sink) {
    sink->notifyInfo(message, duration_ms);
  }
}

inline void notifySuccess(
    INotificationSink *sink, std::string_view message,
    int duration_ms = INotificationSink::kDefaultSuccessDurationMs) {
  if (sink) {
    sink->notifySuccess(message, duration_ms);
  }
}

inline void notifyWarning(
    INotificationSink *sink, std::string_view message,
    int duration_ms = INotificationSink::kDefaultWarningDurationMs) {
  if (sink) {
    sink->notifyWarning(message, duration_ms);
  }
}

inline void notifyError(
    INotificationSink *sink, std::string_view message,
    int duration_ms = INotificationSink::kDefaultErrorDurationMs) {
  if (sink) {
    sink->notifyError(message, duration_ms);
  }
}

} // namespace MapEditor::Core
