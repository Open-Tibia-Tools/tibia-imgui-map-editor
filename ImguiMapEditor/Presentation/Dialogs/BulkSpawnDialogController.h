#pragma once

#include "Services/Selection/BulkSpawnOperations.h"
#include <cstdint>

namespace MapEditor::Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace MapEditor::Core

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::UI {
class BulkSpawnValueDialog;
} // namespace MapEditor::UI

namespace MapEditor::Presentation {

enum class BulkSpawnRequestStatus : uint8_t {
  OpenedDialog = 0,
  NothingSelected,
  InvalidContext,
};

/**
 * Coordinates the modal BulkSpawnValueDialog flow for Selection bulk
 * "Change spawn size..." and "Change spawn timer..." operations.
 *
 * Value-owned inside DialogContainer alongside UI::BulkSpawnValueDialog.
 * Binds pending requests to SessionID so tab switches, closes, or map reloads
 * can never mutate the wrong map.
 */
class BulkSpawnDialogController {
public:
  using SessionID = uint64_t;

  struct RequestContext {
    UI::BulkSpawnValueDialog *dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::Selection::SelectionService *selection = nullptr;
    SessionID session_id = 0;
    int32_t max_spawn_radius = Services::Selection::kDefaultMaxSpawnSize;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  struct ProcessContext {
    UI::BulkSpawnValueDialog *dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    SessionID active_session_id = 0;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  [[nodiscard]] BulkSpawnRequestStatus
  requestChangeSpawnSize(const RequestContext &ctx);

  [[nodiscard]] BulkSpawnRequestStatus
  requestChangeSpawnTimer(const RequestContext &ctx);

  /**
   * Clears pending modal state and safely resets the dialog.
   * Call on tab switch, tab close, session destroy, or map reload.
   */
  void cancel(UI::BulkSpawnValueDialog *dialog = nullptr) noexcept;

  /**
   * Cancels pending modal state only if it belongs to session_id.
   */
  void cancelIfSession(SessionID session_id,
                       UI::BulkSpawnValueDialog *dialog = nullptr) noexcept;

  /**
   * Renders BulkSpawnValueDialog every frame and, on confirmation, validates
   * active_session_id, executes BulkSpawnOperations, and displays status
   * feedback when show_notifications is true.
   */
  void processFrame(const ProcessContext &ctx);

  [[nodiscard]] bool hasPending() const noexcept { return pending_.active; }
  [[nodiscard]] SessionID pendingSessionId() const noexcept {
    return pending_.session_id;
  }

private:
  enum class OperationKind : uint8_t {
    None = 0,
    SpawnSize,
    SpawnTimer,
  };

  struct PendingRequest {
    SessionID session_id = 0;
    OperationKind kind = OperationKind::None;
    int32_t max_spawn_radius = Services::Selection::kDefaultMaxSpawnSize;
    bool active = false;
  };

  PendingRequest pending_{};
  UI::BulkSpawnValueDialog *active_dialog_ = nullptr;
};

} // namespace MapEditor::Presentation
