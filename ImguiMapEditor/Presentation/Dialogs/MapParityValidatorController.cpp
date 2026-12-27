#include "Presentation/Dialogs/MapParityValidatorController.h"

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"

#include <format>
#include <utility>

namespace MapEditor::Presentation {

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
  if (last_session_id_ == session_id) {
    dialog_.reset();
    dialog_.close();
    validator_.clearCache();
    last_scanned_map_instance_id_ = 0u;
    last_session_id_ = 0u;
  }
}

void MapParityValidatorController::resetSessionState() noexcept {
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

void MapParityValidatorController::render() {
  if (!dialog_.isOpen()) {
    return;
  }

  const LiveContext live = resolveLiveContext();
  if (live.session_id != last_session_id_) {
    dialog_.reset();
    last_session_id_ = live.session_id;
  }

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
      .on_close = [this]() { close(); },
  };
  dialog_.render(vm, cbs);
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
