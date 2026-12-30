#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/ISessionTabProvider.h"
#include "Core/ScopedOwnerToken.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapCleanupService.h"

#include <cstdint>
#include <functional>

namespace MapEditor::Brushes {
class BrushSystem;
} // namespace MapEditor::Brushes

namespace MapEditor::Presentation {

/**
 * Coordinates cleanup and whole-map brush confirmations via
 * Core::UserFeedback::IFeedbackSink::requestChoice and executes confirmed
 * bulk map tasks via IOperationRunner::startTimeSlicedTask.
 */
class CleanupController {
public:
  enum class CleanupType {
    None,
    InvalidItems,
    HouseItems,
    InvalidZones,
    InvalidHouses,
    BorderizeMap,
    RandomizeMap
  };

  struct Context {
    Core::ISessionTabProvider *tab_manager = nullptr;
    Services::ClientDataService *client_data = nullptr;
    std::function<Services::ClientDataService *()> resolve_client_data;
    Rendering::RenderingManager *rendering_manager = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Core::UserFeedback::IOperationRunner *operation_runner = nullptr;
  };

  void setOperationRunner(
      Core::UserFeedback::IOperationRunner *runner) noexcept {
    operation_runner_ = runner;
  }

  void cancelPending() noexcept { owner_.cancelPending(); }

  /**
   * Request a cleanup operation by posting a session-scoped ChoiceRequest on
   * ctx.feedback. Executes the cleanup task when the user confirms.
   */
  void requestCleanup(CleanupType type, const Context &ctx);

private:
  void executeCleanup(CleanupType type, uint64_t session_id,
                      const Context &ctx);

  Core::UserFeedback::IOperationRunner *operation_runner_ = nullptr;
  Core::ScopedOwner owner_;
};

} // namespace MapEditor::Presentation
