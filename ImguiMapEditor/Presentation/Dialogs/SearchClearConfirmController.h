#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Domain/Position.h"
#include "Services/Map/ItemPropertyClearService.h"

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::UI {
class ConfirmationDialog;
} // namespace MapEditor::UI

namespace MapEditor::Presentation {

/**
 * Outcome returned by SearchClearConfirmController::requestClear().
 * Allows callers to emit an immediate info/warning toast when nothing is
 * clearable instead of opening an empty destructive modal.
 */
enum class ClearRequestStatus : uint8_t {
  OpenedDialog = 0,
  NothingClearable,
  TargetsMissing,
  InvalidContext,
};

/**
 * Coordinates destructive confirmation modal flow for clearing item properties
 * triggered from Search Results (single item, multi-selection, or group).
 *
 * Value-owned inside DialogContainer alongside a dedicated
 * UI::ConfirmationDialog instance. Binds pending requests to SessionID so tab
 * switches, closes, or client reloads can never mutate the wrong map.
 */
class SearchClearConfirmController {
public:
  using SessionID = uint64_t;

  struct RequestContext {
    UI::ConfirmationDialog *dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    SessionID session_id = 0;
    std::vector<std::pair<Domain::Position, uint64_t>> targets;
    std::string scope_label;
    std::string operation_label = "Clear Group Item Properties";
    bool is_single_item = false;
  };

  struct ProcessContext {
    UI::ConfirmationDialog *dialog = nullptr;
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    SessionID active_session_id = 0;
    std::function<void(std::span<const Domain::Position>, size_t)> on_mutated;
    bool show_notifications = true;
  };

  /**
   * Formats the ASCII-safe destructive confirmation warning body listing exact
   * item/tile counts, cleared properties (highlighting non-empty containers),
   * preserved fields, and Ctrl+Z undoability.
   */
  [[nodiscard]] static std::string formatWarningMessage(
      const Services::Map::ClearablePropertiesSummary &summary,
      std::string_view scope_label, bool is_single_item,
      const Domain::Position *single_pos = nullptr);

  /**
   * Inspects candidate targets against the live map via
   * Services::Map::inspectClearableItemProperties(). If at least one clearable
   * item exists, stores pending state and opens UI::ConfirmationDialog in
   * Pattern A destructive style; otherwise returns NothingClearable or
   * TargetsMissing without opening the modal.
   */
  [[nodiscard]] ClearRequestStatus requestClear(const RequestContext &ctx);

  /**
   * Clears pending confirmation state and safely resets the confirmation
   * dialog. Call on tab switch, session destroy, or client data unload.
   */
  void cancel(UI::ConfirmationDialog *dialog = nullptr) noexcept;

  /**
   * Cancels pending confirmation only if it belongs to session_id.
   */
  void cancelIfSession(SessionID session_id,
                       UI::ConfirmationDialog *dialog = nullptr) noexcept;

  /**
   * Renders the confirmation dialog every frame and, on user confirmation,
   * validates active_session_id, executes clearSingleItemProperties (1 target)
   * or clearBatchItemProperties (> 1 targets), notifies on_mutated, displays
   * result toast (when show_notifications is true), and clears pending state.
   */
  void processFrame(const ProcessContext &ctx);

  [[nodiscard]] bool hasPending() const noexcept { return pending_.active; }
  [[nodiscard]] SessionID pendingSessionId() const noexcept {
    return pending_.session_id;
  }

private:
  struct PendingClearRequest {
    SessionID session_id = 0;
    std::vector<std::pair<Domain::Position, uint64_t>> targets;
    std::string scope_label;
    std::string operation_label;
    bool is_single_item = false;
    bool active = false;
  };

  PendingClearRequest pending_{};
  UI::ConfirmationDialog *active_dialog_ = nullptr;
};

} // namespace MapEditor::Presentation
