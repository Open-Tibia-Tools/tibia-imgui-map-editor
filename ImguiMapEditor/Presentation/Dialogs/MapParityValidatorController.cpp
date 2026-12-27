#include "Presentation/Dialogs/MapParityValidatorController.h"

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"
#include "Services/ViewSettings.h"

#include <algorithm>
#include <exception>
#include <format>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Presentation {
namespace {

constexpr size_t kMaxPreSavePreviewErrors = 5u;

[[nodiscard]] UI::PreSaveGateSummary
buildPreSaveSummary(const Services::ParityScanReport &report,
                    const std::string &map_name, std::string format_summary) {
  UI::PreSaveGateSummary summary;
  summary.map_name = map_name;
  summary.format_summary = std::move(format_summary);
  summary.error_count = report.error_count;
  summary.warning_count = report.warning_count;
  summary.fixable_count = report.fixable_count;
  summary.top_errors.reserve(
      std::min(kMaxPreSavePreviewErrors, report.error_count));
  for (const auto &issue : report.issues) {
    if (issue.severity == Services::ParitySeverity::Error) {
      summary.top_errors.push_back(issue);
      if (summary.top_errors.size() >= kMaxPreSavePreviewErrors) {
        break;
      }
    }
  }
  return summary;
}

} // namespace

MapParityValidatorController::LiveContext
MapParityValidatorController::resolveLiveContext() const {
  return live_context_provider_ ? live_context_provider_() : LiveContext{};
}

void MapParityValidatorController::setLiveContextProvider(
    LiveContextProvider provider) {
  live_context_provider_ = std::move(provider);
}

void MapParityValidatorController::setCallbacks(Callbacks callbacks) {
  callbacks_ = std::move(callbacks);
}

void MapParityValidatorController::emitNotification(
    Core::NotificationLevel level, std::string_view message) const {
  if (callbacks_.on_notify) {
    callbacks_.on_notify(level, message);
  }
}

void MapParityValidatorController::cancelPendingSaveGate(
    bool invoke_cancel) noexcept {
  pending_gate_session_id_ = 0u;
  pending_save_callback_ = nullptr;
  auto cancel = std::exchange(pending_cancel_callback_, nullptr);
  pre_save_gate_modal_.close();
  if (invoke_cancel && cancel) {
    try {
      cancel();
    } catch (const std::exception &e) {
      spdlog::warn("MapParityValidatorController: cancel callback threw: {}",
                   e.what());
    }
  }
}

void MapParityValidatorController::onSessionChanged(
    SessionID active_session_id) {
  if (active_session_id == last_session_id_) {
    return;
  }
  last_session_id_ = active_session_id;
  dialog_.reset();
  if (active_session_id == 0u) {
    validator_.clearCache();
    last_scanned_map_instance_id_ = 0u;
    return;
  }
  if (dialog_.isOpen()) {
    (void)rescan();
  }
}

void MapParityValidatorController::detachSession(
    SessionID session_id) noexcept {
  if (session_id == 0u) {
    return;
  }
  if (pending_gate_session_id_ == session_id) {
    cancelPendingSaveGate(/*invoke_cancel=*/true);
  }
  if (last_session_id_ == session_id) {
    dialog_.reset();
    dialog_.close();
    validator_.clearCache();
    last_scanned_map_instance_id_ = 0u;
    last_session_id_ = 0u;
  }
}

void MapParityValidatorController::resetSessionState() noexcept {
  cancelPendingSaveGate(/*invoke_cancel=*/true);
  dialog_.reset();
  dialog_.close();
  validator_.clearCache();
  last_scanned_map_instance_id_ = 0u;
  last_session_id_ = 0u;
}

void MapParityValidatorController::open() {
  dialog_.open();
  const LiveContext live = resolveLiveContext();
  if (live.map) {
    (void)rescanWith(live);
  }
}

void MapParityValidatorController::close() noexcept { dialog_.close(); }

const Services::ParityScanReport &
MapParityValidatorController::rescanWith(const LiveContext &live) {
  if (!live.map) {
    validator_.clearCache();
    last_scanned_map_instance_id_ = 0u;
    last_session_id_ = 0u;
    return validator_.getLastReport();
  }
  const auto &report = validator_.scan(*live.map, live.catalog,
                                       live.catalog_epoch, live.client_version);
  last_scanned_map_instance_id_ = live.map->getInstanceId();
  last_session_id_ = live.session_id;
  return report;
}

const Services::ParityScanReport &MapParityValidatorController::rescan() {
  return rescanWith(resolveLiveContext());
}

void MapParityValidatorController::notifyFixApplied(
    const LiveContext &live, const Services::ParityFixResult &result,
    std::string_view success_message) {
  if (callbacks_.on_map_mutated) {
    callbacks_.on_map_mutated(live.session_id, result.affected_positions,
                              result.map_properties_changed);
  }
  (void)rescan();
  emitNotification(Core::NotificationLevel::Success, success_message);
}

Services::ParityFixResult
MapParityValidatorController::fixIssue(uint32_t issue_id) {
  Services::ParityFixResult empty{};
  const LiveContext live = resolveLiveContext();
  if (!live.map || issue_id == 0u) {
    return empty;
  }

  if (last_scanned_map_instance_id_ != live.map->getInstanceId()) {
    (void)rescanWith(live);
  }

  const auto &issues = validator_.getLastReport().issues;
  const Services::ParityIssue *target = nullptr;
  for (const auto &issue : issues) {
    if (issue.id == issue_id) {
      target = &issue;
      break;
    }
  }
  if (!target || !target->can_auto_fix) {
    return empty;
  }

  const Services::ParityIssue target_copy = *target;
  const auto &ver = live.map->getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      live.map->getFormatProfile(), live.client_version,
      ver.items_major_version, ver.items_minor_version);

  const Services::ParityFixResult res = validator_.fixIssue(
      *live.map, live.catalog, rules, target_copy, live.history);
  if (res.anyChanged()) {
    notifyFixApplied(
        live, res,
        std::format("Fixed parity issue: {} (Ctrl+Z to undo).",
                    Services::parityRuleLabel(target_copy.rule)));
  } else {
    emitNotification(Core::NotificationLevel::Info,
                     "No changes were needed for this parity issue.");
  }
  return res;
}

Services::ParityFixResult MapParityValidatorController::fixAllSafe() {
  Services::ParityFixResult empty{};
  const LiveContext live = resolveLiveContext();
  if (!live.map) {
    return empty;
  }

  if (last_scanned_map_instance_id_ != live.map->getInstanceId()) {
    (void)rescanWith(live);
  }

  const auto &ver = live.map->getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      live.map->getFormatProfile(), live.client_version,
      ver.items_major_version, ver.items_minor_version);

  const Services::ParityFixResult res = validator_.fixAllSafe(
      *live.map, live.catalog, rules, validator_.getLastReport().issues,
      live.history);
  if (res.anyChanged()) {
    notifyFixApplied(
        live, res,
        std::format("Fixed {} parity issue(s) (Ctrl+Z to undo).",
                    res.issues_fixed));
  } else {
    emitNotification(Core::NotificationLevel::Info,
                     "No auto-fixable parity issues found.");
  }
  return res;
}

SaveGateOutcome MapParityValidatorController::requestSaveWithParityGate(
    std::function<void()> on_proceed_save,
    std::function<void()> on_cancel_save) {
  return requestSaveWithParityGateFor(resolveLiveContext(),
                                      std::move(on_proceed_save),
                                      std::move(on_cancel_save));
}

SaveGateOutcome MapParityValidatorController::requestSaveWithParityGateFor(
    const LiveContext &target, std::function<void()> on_proceed_save,
    std::function<void()> on_cancel_save) {
  if (!target.map) {
    if (on_cancel_save) {
      on_cancel_save();
    }
    return SaveGateOutcome::NoActiveMap;
  }

  cancelPendingSaveGate(/*invoke_cancel=*/true);

  const LiveContext active = resolveLiveContext();
  const bool target_is_active =
      (active.map == nullptr) ||
      (active.map->getInstanceId() == target.map->getInstanceId());

  Services::MapParityValidator inactive_validator;
  const Services::ParityScanReport &report =
      target_is_active
          ? rescanWith(target)
          : inactive_validator.scan(*target.map, target.catalog,
                                    target.catalog_epoch,
                                    target.client_version);

  if (report.error_count == 0u) {
    if (report.warning_count > 0u) {
      emitNotification(
          Core::NotificationLevel::Warning,
          std::format(
              "Saving with {} parity warning(s) - open Map Parity Validator to review.",
              report.warning_count));
      if (on_proceed_save) {
        on_proceed_save();
      }
      return SaveGateOutcome::ProceededWithWarnings;
    }
    if (on_proceed_save) {
      on_proceed_save();
    }
    return SaveGateOutcome::ProceededImmediately;
  }

  pending_gate_session_id_ = target.session_id;
  pending_save_callback_ = std::move(on_proceed_save);
  pending_cancel_callback_ = std::move(on_cancel_save);
  const std::string display_name =
      !target.map_name.empty() ? target.map_name : target.map->getName();
  pre_save_gate_modal_.open(buildPreSaveSummary(
      report, display_name,
      buildFormatSummary(target.map, target.client_version)));
  return SaveGateOutcome::BlockedForReview;
}

void MapParityValidatorController::handlePreSaveGateResult(
    UI::PreSaveGateResult result) {
  switch (result) {
  case UI::PreSaveGateResult::None:
    return;
  case UI::PreSaveGateResult::ReviewIssues: {
    const SessionID gate_sid = std::exchange(pending_gate_session_id_, 0u);
    pending_save_callback_ = nullptr;
    auto cancel = std::exchange(pending_cancel_callback_, nullptr);
    pre_save_gate_modal_.close();
    if (cancel) {
      cancel();
    }
    if (gate_sid != 0u && callbacks_.on_focus_session) {
      callbacks_.on_focus_session(gate_sid);
    }
    open();
    return;
  }
  case UI::PreSaveGateResult::SaveAnyway: {
    pending_gate_session_id_ = 0u;
    pending_cancel_callback_ = nullptr;
    auto proceed = std::exchange(pending_save_callback_, nullptr);
    pre_save_gate_modal_.close();
    if (proceed) {
      proceed();
    }
    return;
  }
  case UI::PreSaveGateResult::Cancel: {
    pending_gate_session_id_ = 0u;
    pending_save_callback_ = nullptr;
    auto cancel = std::exchange(pending_cancel_callback_, nullptr);
    pre_save_gate_modal_.close();
    if (cancel) {
      cancel();
    }
    return;
  }
  }
}

void MapParityValidatorController::render() {
  const LiveContext live = resolveLiveContext();
  if (live.session_id != last_session_id_) {
    dialog_.reset();
    last_session_id_ = live.session_id;
  }

  if (dialog_.isOpen()) {
    if (!live.map) {
      if (last_scanned_map_instance_id_ != 0u) {
        validator_.clearCache();
        last_scanned_map_instance_id_ = 0u;
      }
    } else if (last_scanned_map_instance_id_ != live.map->getInstanceId()) {
      (void)rescanWith(live);
    }

    UI::ParityValidatorViewModel vm;
    vm.has_map = (live.map != nullptr);
    vm.map_name = !live.map_name.empty()
                      ? live.map_name
                      : (live.map ? live.map->getName() : std::string{});
    vm.format_summary = buildFormatSummary(live.map, live.client_version);
    vm.report = live.map ? &getLastReport() : nullptr;
    vm.show_parity_overlay =
        live.view_settings ? live.view_settings->show_parity_warnings : true;
    vm.pre_save_gate_open = pre_save_gate_modal_.isOpen();

    UI::ParityValidatorCallbacks cbs{
        .on_rescan = [this]() { (void)rescan(); },
        .on_fix_issue = [this](uint32_t issue_id) { (void)fixIssue(issue_id); },
        .on_fix_all_safe = [this]() { (void)fixAllSafe(); },
        .on_jump_to_pos =
            [this](const Domain::Position &pos) {
              if (callbacks_.on_jump_to_pos) {
                callbacks_.on_jump_to_pos(pos);
              }
            },
        .on_toggle_parity_overlay =
            [this](bool enabled) {
              const LiveContext cur = resolveLiveContext();
              if (cur.view_settings) {
                cur.view_settings->show_parity_warnings = enabled;
              }
            },
        .on_close = [this]() { close(); },
    };
    dialog_.render(vm, cbs);
  }

  const UI::PreSaveGateResult gate_result = pre_save_gate_modal_.render();
  if (gate_result != UI::PreSaveGateResult::None) {
    handlePreSaveGateResult(gate_result);
  }
}

std::string MapParityValidatorController::buildFormatSummary(
    const Domain::ChunkedMap *map, const Domain::ClientVersion *client) {
  if (!map) {
    return {};
  }
  const auto &ver = map->getVersion();
  Domain::MapSummaryOptions opts{};
  if (client && !client->getName().empty()) {
    opts.client_label = client->getName();
  } else if (client) {
    opts.client_version_number = client->getVersion();
  }
  opts.items_major = ver.items_major_version;
  opts.items_minor = ver.items_minor_version;
  opts.include_items_version = true;
  opts.include_spawns = false;
  opts.include_zones = false;
  opts.include_attr_map = true;
  opts.include_strict_attr_label = false;
  opts.include_compression = true;
  opts.include_uncompressed_label = false;
  return Domain::formatMapSummaryLine(map->getFormatProfile(), opts);
}

} // namespace MapEditor::Presentation
