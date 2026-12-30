#include "Presentation/Dialogs/SearchClearConfirmController.h"

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "Core/Feedback/FeedbackHelpers.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::Presentation {
namespace {

constexpr const char *kDialogTitle = "Clear Item Properties";

[[nodiscard]] constexpr const char *pluralize(size_t count,
                                              const char *singular,
                                              const char *plural) noexcept {
  return count == 1u ? singular : plural;
}

} // namespace

std::string SearchClearConfirmController::formatWarningMessage(
    const Services::Map::ClearablePropertiesSummary &summary,
    std::string_view scope_label, bool is_single_item,
    const Domain::Position *single_pos) {
  std::string msg;
  msg.reserve(420u);

  const size_t items = summary.clearable_items;
  const size_t tiles = summary.affected_tiles;

  if (is_single_item && single_pos != nullptr) {
    if (!scope_label.empty()) {
      msg += std::format(
          "Clear properties on \"{}\" at [{}, {}, {}] (1 item on 1 tile)?\n\n",
          scope_label, single_pos->x, single_pos->y, single_pos->z);
    } else {
      msg += std::format(
          "Clear properties on item at [{}, {}, {}] (1 item on 1 tile)?\n\n",
          single_pos->x, single_pos->y, single_pos->z);
    }
  } else if (scope_label.empty() || scope_label == "Selected Items") {
    msg += std::format("Clear properties on {} selected {} across {} {}?\n\n",
                       items, pluralize(items, "item", "items"), tiles,
                       pluralize(tiles, "tile", "tiles"));
  } else {
    msg += std::format(
        "Clear properties on {} {} across {} {} in group \"{}\"?\n\n", items,
        pluralize(items, "item", "items"), tiles,
        pluralize(tiles, "tile", "tiles"), scope_label);
  }

  msg += "This will permanently clear:\n";

  const bool show_field_counts = !is_single_item && items > 1u;
  if (show_field_counts && summary.items_with_aid > 0u) {
    msg += std::format("- Action ID (AID) ({} {})\n", summary.items_with_aid,
                       pluralize(summary.items_with_aid, "item", "items"));
  } else {
    msg += "- Action ID (AID)\n";
  }

  if (show_field_counts && summary.items_with_uid > 0u) {
    msg += std::format("- Unique ID (UID) ({} {})\n", summary.items_with_uid,
                       pluralize(summary.items_with_uid, "item", "items"));
  } else {
    msg += "- Unique ID (UID)\n";
  }

  if (show_field_counts && summary.items_with_text_or_desc > 0u) {
    msg += std::format(
        "- Text / Description ({} {})\n", summary.items_with_text_or_desc,
        pluralize(summary.items_with_text_or_desc, "item", "items"));
  } else {
    msg += "- Text / Description\n";
  }

  if (summary.non_empty_containers > 0u) {
    msg += std::format(
        "- Container Contents ({} non-empty {} will be emptied)\n\n",
        summary.non_empty_containers,
        pluralize(summary.non_empty_containers, "container", "containers"));
  } else {
    msg += "- Container Contents\n\n";
  }

  msg += "Preserved: server ID, count, charges, and teleport destination.\n";
  if (is_single_item || items <= 1u) {
    msg += "You can undo this operation with Ctrl+Z.";
  } else {
    msg += "You can undo this entire batch in one step with Ctrl+Z.";
  }
  return msg;
}

ClearRequestStatus
SearchClearConfirmController::requestClear(const RequestContext &ctx) {
  if (!ctx.feedback || !ctx.map || ctx.targets.empty()) {
    return ClearRequestStatus::InvalidContext;
  }

  const Services::Map::ClearablePropertiesSummary summary =
      Services::Map::inspectClearableItemProperties(*ctx.map, ctx.targets);
  if (summary.clearable_items == 0u) {
    return summary.live_items_found > 0u ? ClearRequestStatus::NothingClearable
                                         : ClearRequestStatus::TargetsMissing;
  }

  cancel();

  pending_.session_id = ctx.session_id;
  pending_.targets = ctx.targets;
  pending_.scope_label = ctx.scope_label;
  pending_.operation_label = ctx.operation_label.empty()
                                 ? std::string("Clear Group Item Properties")
                                 : ctx.operation_label;
  pending_.is_single_item = ctx.is_single_item;
  pending_.active = true;

  const Domain::Position *single_pos =
      (ctx.is_single_item && ctx.targets.size() == 1u) ? &ctx.targets[0].first
                                                       : nullptr;
  const std::string message = formatWarningMessage(
      summary, pending_.scope_label, pending_.is_single_item, single_pos);

  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedback,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = Core::UserFeedback::Severity::Warning,
          .title = kDialogTitle,
          .message = message,
          .source = "SearchClear",
          .scope_session_id = ctx.session_id != 0u
                                  ? std::optional<uint64_t>(ctx.session_id)
                                  : std::nullopt,
          .owner_token = owner_.token(),
          .confirm_label = "Clear Properties",
          .confirm_icon = ICON_FA_ERASER,
          .confirm_emphasis =
              Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, map = ctx.map, history = ctx.history,
               on_mutated = ctx.on_mutated,
               show_notifications = ctx.show_notifications,
               feedback = ctx.feedback]() {
                executePendingClear(map, history, on_mutated,
                                    show_notifications, feedback);
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel = [this]() { pending_ = {}; },
      });
  return ClearRequestStatus::OpenedDialog;
}

void SearchClearConfirmController::cancel() noexcept {
  owner_.cancelPending();
  pending_ = {};
}

void SearchClearConfirmController::cancelIfSession(
    SessionID session_id) noexcept {
  if (pending_.active && pending_.session_id == session_id) {
    cancel();
  }
}

void SearchClearConfirmController::executePendingClear(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    const MutatedCallback &on_mutated, bool show_notifications,
    Core::UserFeedback::IFeedbackSink *feedback) {
  PendingClearRequest req = std::exchange(pending_, {});
  if (!req.active || !map || req.targets.empty()) {
    return;
  }

  Services::Map::ItemPropertyClearResult clear_result{};
  if (req.targets.size() == 1u) {
    clear_result = Services::Map::clearSingleItemProperties(
        *map, history, req.targets[0].first, req.targets[0].second);
  } else {
    clear_result = Services::Map::clearBatchItemProperties(
        *map, history, req.targets, req.operation_label);
  }

  if (clear_result.items_cleared > 0u) {
    if (on_mutated) {
      on_mutated(clear_result.mutated_positions, clear_result.items_cleared);
    }
    std::string msg =
        req.is_single_item
            ? std::string("Cleared item properties.")
            : std::format("Cleared properties on {} {}.",
                          clear_result.items_cleared,
                          pluralize(clear_result.items_cleared, "item",
                                    "items"));
    Core::UserFeedback::postStatusOrLog(
        feedback, Core::UserFeedback::Severity::Success, "SearchClear",
        std::move(msg), show_notifications);
  } else {
    Core::UserFeedback::postStatusOrLog(
        feedback, Core::UserFeedback::Severity::Warning, "SearchClear",
        "Targets no longer have clearable properties - refresh search results.",
        show_notifications);
  }
}

} // namespace MapEditor::Presentation
