#pragma once
#include "Application/MapOperationHandler.h"
#include "Core/INotificationSink.h"
#include "ImGuiNotify.hpp"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <string_view>

namespace MapEditor::Presentation {

/**
 * Maps internal notification types to ImGui toast types.
 */
[[nodiscard]] inline ImGuiToastType
mapToToastType(AppLogic::MapOperationHandler::NotificationType type) noexcept {
  switch (type) {
  case AppLogic::MapOperationHandler::NotificationType::Success:
    return ImGuiToastType::Success;
  case AppLogic::MapOperationHandler::NotificationType::Error:
    return ImGuiToastType::Error;
  case AppLogic::MapOperationHandler::NotificationType::Warning:
    return ImGuiToastType::Warning;
  case AppLogic::MapOperationHandler::NotificationType::Info:
  default:
    return ImGuiToastType::Info;
  }
}

[[nodiscard]] inline ImGuiToastType
mapToToastType(Core::NotificationLevel level) noexcept {
  switch (level) {
  case Core::NotificationLevel::Success:
    return ImGuiToastType::Success;
  case Core::NotificationLevel::Error:
    return ImGuiToastType::Error;
  case Core::NotificationLevel::Warning:
    return ImGuiToastType::Warning;
  case Core::NotificationLevel::Info:
    return ImGuiToastType::Info;
  }
  return ImGuiToastType::Info;
}

/**
 * Shows a notification toast with direct ImGuiToastType.
 */
inline void showNotification(
    ImGuiToastType type, std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultSuccessDurationMs) {
  const int len = static_cast<int>(
      std::min<size_t>(message.size(),
                       static_cast<size_t>(std::numeric_limits<int>::max())));
  ImGui::InsertNotification(
      {type, duration_ms, "%.*s", len, message.empty() ? "" : message.data()});
}

/**
 * Shows a notification toast with the appropriate type.
 * @param type The notification type from MapOperationHandler
 * @param message The message to display
 * @param duration_ms Toast display duration in milliseconds (default: 3000)
 */
inline void showNotification(
    AppLogic::MapOperationHandler::NotificationType type,
    std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultSuccessDurationMs) {
  showNotification(mapToToastType(type), message, duration_ms);
}

/**
 * Shows a notification toast from raw type integer.
 * @param type The notification type as integer
 * @param message The message to display
 * @param duration_ms Toast display duration in milliseconds (default: 3000)
 */
inline void showNotification(
    int type, std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultSuccessDurationMs) {
  showNotification(
      static_cast<AppLogic::MapOperationHandler::NotificationType>(type),
      message, duration_ms);
}

// Convenience functions for common notification types
inline void showSuccess(
    std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultSuccessDurationMs) {
  showNotification(ImGuiToastType::Success, message, duration_ms);
}

inline void showError(
    std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultErrorDurationMs) {
  showNotification(ImGuiToastType::Error, message, duration_ms);
}

inline void showWarning(
    std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultWarningDurationMs) {
  showNotification(ImGuiToastType::Warning, message, duration_ms);
}

inline void showInfo(
    std::string_view message,
    int duration_ms = Core::INotificationSink::kDefaultInfoDurationMs) {
  showNotification(ImGuiToastType::Info, message, duration_ms);
}

/**
 * Presentation-layer adapter implementing Core::INotificationSink via
 * ImGuiNotify toasts. Owned by the composition root (Application) and injected
 * into UI views as a non-owning Core::INotificationSink*.
 */
class ToastNotificationSink final : public Core::INotificationSink {
public:
  void notify(Core::NotificationLevel level, std::string_view message,
              int duration_ms) override {
    showNotification(mapToToastType(level), message, duration_ms);
  }
};

} // namespace MapEditor::Presentation
