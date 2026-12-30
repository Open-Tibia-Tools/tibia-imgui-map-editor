#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "Services/Map/ItemPropertyClearService.h"

namespace MapEditor::Core::UserFeedback {
class IFeedbackSink;
} // namespace MapEditor::Core::UserFeedback

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Presentation {

/**
 * Outcome returned by SearchClearConfirmController::requestClear().
 * Allows callers to emit an immediate info/warning status notice when nothing
 * is clearable instead of opening an empty destructive modal.
 */
enum class ClearRequestStatus : uint8_t {
  OpenedDialog = 0,
  NothingClearable,
  TargetsMissing,
  InvalidContext,
};

/**
 * Coordinates destructive confirmation modal flow for clearing item properties
 * triggered from Search Results (single item, multi-selection, or group) via
 * Core::UserFeedback::IFeedbackSink::requestChoice().
 *
 * Binds pending requests to SessionID and Core::ScopedOwner so tab switches,
 * closes, or client reloads can never mutate the wrong map.
 */
class SearchClearConfirmController {
public:
  using SessionID = uint64_t;
  using MutatedCallback =
      std::function<void(std::span<const Domain::Position>, size_t)>;

  struct RequestContext {
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    SessionID session_id = 0;
    std::vector<std::pair<Domain::Position, uint64_t>> targets;
    std::string scope_label;
    std::string operation_label = "Clear Group Item Properties";
    bool is_single_item = false;
    MutatedCallback on_mutated;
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
   * item exists, stores pending state and requests a destructive Pattern A
   * choice via ctx.feedback; otherwise returns NothingClearable or
   * TargetsMissing without opening a modal.
   */
  [[nodiscard]] ClearRequestStatus requestClear(const RequestContext &ctx);

  /**
   * Clears pending confirmation state and invalidates any queued choice modal.
   * Call on tab switch, session destroy, or client data unload.
   */
  void cancel() noexcept;

  /**
   * Cancels pending confirmation only if it belongs to session_id.
   */
  void cancelIfSession(SessionID session_id) noexcept;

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

  void executePendingClear(Domain::ChunkedMap *map,
                           Domain::History::HistoryManager *history,
                           const MutatedCallback &on_mutated,
                           bool show_notifications,
                           Core::UserFeedback::IFeedbackSink *feedback);

  Core::ScopedOwner owner_{};
  PendingClearRequest pending_{};
};

} // namespace MapEditor::Presentation
