#pragma once

#include "Core/INotificationSink.h"
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor::Services {

/**
 * Logging-only implementation of Core::INotificationSink backed by spdlog.
 * Replaces legacy ImGuiNotify toast popups.
 */
class LoggingNotificationSink final : public Core::INotificationSink {
public:
  void notify(Core::NotificationLevel level, std::string_view message,
              int /*duration_ms*/) override {
    if (message.empty()) {
      return;
    }
    switch (level) {
    case Core::NotificationLevel::Info:
    case Core::NotificationLevel::Success:
      spdlog::info("{}", message);
      break;
    case Core::NotificationLevel::Warning:
      spdlog::warn("{}", message);
      break;
    case Core::NotificationLevel::Error:
      spdlog::error("{}", message);
      break;
    }
  }
};

} // namespace MapEditor::Services
