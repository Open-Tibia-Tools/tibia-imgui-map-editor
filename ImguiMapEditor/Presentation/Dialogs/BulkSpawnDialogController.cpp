#include "Presentation/Dialogs/BulkSpawnDialogController.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Dialogs/BulkSpawnValueDialog.h"
#include <algorithm>
#include <format>
#include <utility>

namespace MapEditor::Presentation {

namespace BulkOps = Services::Selection::BulkSpawnOperations;
using Services::Selection::BulkSpawnSelectionSummary;
using Services::Selection::BulkSpawnSizeTarget;

BulkSpawnRequestStatus
BulkSpawnDialogController::requestChangeSpawnSize(const RequestContext &ctx) {
  if (!ctx.dialog || !ctx.map || !ctx.selection) {
    return BulkSpawnRequestStatus::InvalidContext;
  }

  const BulkSpawnSelectionSummary summary =
      BulkOps::summarizeSelectedSpawnsAndCreatures(*ctx.map, *ctx.selection);
  if (summary.spawn_count == 0u) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Info, "BulkSpawn",
        "No spawns selected.", ctx.show_notifications);
    return BulkSpawnRequestStatus::NothingSelected;
  }

  const int32_t max_radius = std::max(Services::Selection::kMinSpawnSize,
                                      ctx.max_spawn_radius);
  const bool split_spawns = ctx.map->getFormatProfile().usesSplitSpawns();

  UI::BulkSpawnValueDialog::Options options{};
  options.title = "Change Spawn Size";
  options.summary = std::format("Selected spawns: {}", summary.spawn_count);
  options.field_label = "Spawn size (radius):";
  options.input_tooltip = std::format(
      "Valid range: {}-{} tiles", Services::Selection::kMinSpawnSize,
      max_radius);
  options.min_value = Services::Selection::kMinSpawnSize;
  options.max_value = max_radius;
  options.initial_value =
      BulkOps::clampSpawnSize(summary.initial_spawn_size, max_radius);
  options.values_differ = !summary.common_spawn_size.has_value();
  options.hint_kind = UI::BulkSpawnValueDialog::ValueHintKind::SpawnRadiusArea;

  options.show_split_target_selector =
      split_spawns &&
      (summary.monster_spawn_count > 0u || summary.npc_spawn_count > 0u);
  options.initial_target = BulkSpawnSizeTarget::Both;
  options.monster_spawn_count = summary.monster_spawn_count;
  options.npc_spawn_count = summary.npc_spawn_count;
  options.monster_initial_value =
      BulkOps::clampSpawnSize(summary.initial_monster_spawn_size, max_radius);
  options.npc_initial_value =
      BulkOps::clampSpawnSize(summary.initial_npc_spawn_size, max_radius);
  options.monster_values_differ =
      !summary.common_monster_spawn_size.has_value();
  options.npc_values_differ = !summary.common_npc_spawn_size.has_value();

  pending_ = PendingRequest{
      .session_id = ctx.session_id,
      .kind = OperationKind::SpawnSize,
      .max_spawn_radius = max_radius,
      .active = true,
  };
  active_dialog_ = ctx.dialog;
  ctx.dialog->open(std::move(options));
  return BulkSpawnRequestStatus::OpenedDialog;
}

BulkSpawnRequestStatus
BulkSpawnDialogController::requestChangeSpawnTimer(const RequestContext &ctx) {
  if (!ctx.dialog || !ctx.map || !ctx.selection) {
    return BulkSpawnRequestStatus::InvalidContext;
  }

  const BulkSpawnSelectionSummary summary =
      BulkOps::summarizeSelectedSpawnsAndCreatures(*ctx.map, *ctx.selection);
  if (summary.monster_count == 0u) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Info, "BulkSpawn",
        "No monsters selected.", ctx.show_notifications);
    return BulkSpawnRequestStatus::NothingSelected;
  }

  UI::BulkSpawnValueDialog::Options options{};
  options.title = "Change Spawn Timer";
  options.summary = std::format("Selected monsters: {}", summary.monster_count);
  options.field_label = "Spawn timer (seconds):";
  options.input_tooltip = std::format(
      "Valid range: {}-{} seconds", Services::Selection::kMinSpawnTimerSeconds,
      Services::Selection::kMaxSpawnTimerSeconds);
  options.min_value = Services::Selection::kMinSpawnTimerSeconds;
  options.max_value = Services::Selection::kMaxSpawnTimerSeconds;
  options.initial_value =
      BulkOps::clampSpawnTimer(summary.initial_monster_spawntime);
  options.values_differ = !summary.common_monster_spawntime.has_value();
  options.hint_kind =
      UI::BulkSpawnValueDialog::ValueHintKind::SpawnTimerSeconds;
  options.alternative_monster_count = summary.alternative_monster_count;
  options.initial_include_alternatives = false;

  pending_ = PendingRequest{
      .session_id = ctx.session_id,
      .kind = OperationKind::SpawnTimer,
      .max_spawn_radius = Services::Selection::kDefaultMaxSpawnSize,
      .active = true,
  };
  active_dialog_ = ctx.dialog;
  ctx.dialog->open(std::move(options));
  return BulkSpawnRequestStatus::OpenedDialog;
}

void BulkSpawnDialogController::cancel(
    UI::BulkSpawnValueDialog *dialog) noexcept {
  UI::BulkSpawnValueDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->reset();
  }
  pending_ = {};
  active_dialog_ = nullptr;
}

void BulkSpawnDialogController::cancelIfSession(
    SessionID session_id, UI::BulkSpawnValueDialog *dialog) noexcept {
  if (pending_.active && pending_.session_id == session_id) {
    cancel(dialog);
  }
}

void BulkSpawnDialogController::processFrame(const ProcessContext &ctx) {
  if (!ctx.dialog) {
    return;
  }

  const UI::BulkSpawnValueDialog::Result result = ctx.dialog->render();
  if (result == UI::BulkSpawnValueDialog::Result::None) {
    return;
  }

  const PendingRequest req = std::exchange(pending_, {});
  active_dialog_ = nullptr;

  if (result != UI::BulkSpawnValueDialog::Result::Confirmed || !req.active ||
      !ctx.document || !ctx.history || ctx.active_session_id != req.session_id) {
    return;
  }

  switch (req.kind) {
  case OperationKind::SpawnSize: {
    const auto edit_result = BulkOps::applyBulkSpawnSize(
        *ctx.document, *ctx.history, ctx.dialog->getValue(),
        req.max_spawn_radius, ctx.dialog->getSizeTarget());
    if (edit_result.updated_count > 0u) {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Success, "BulkSpawn",
          std::format("Updated spawn size to {} on {} spawn(s).",
                      edit_result.applied_value, edit_result.updated_count),
          ctx.show_notifications);
    } else {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Info, "BulkSpawn",
          "No spawn(s) needed updating.", ctx.show_notifications);
    }
    break;
  }
  case OperationKind::SpawnTimer: {
    const auto edit_result = BulkOps::applyBulkMonsterSpawnTimer(
        *ctx.document, *ctx.history, ctx.dialog->getValue(),
        ctx.dialog->includeAlternatives());
    if (edit_result.updated_count > 0u) {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Success, "BulkSpawn",
          std::format("Updated spawn timer to {}s on {} monster(s).",
                      edit_result.applied_value, edit_result.updated_count),
          ctx.show_notifications);
    } else {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Info, "BulkSpawn",
          "No monster(s) needed updating.", ctx.show_notifications);
    }
    break;
  }
  case OperationKind::None:
    break;
  }
}

} // namespace MapEditor::Presentation
