#include "Presentation/Dialogs/MapParityValidatorController.h"

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Presentation/NotificationHelper.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"

#include <format>
#include <imgui.h>
#include <utility>

namespace MapEditor::Presentation {
namespace {

constexpr size_t kMaxPreSavePreviewErrors = 5u;

[[nodiscard]] UI::PreSaveGateSummary
buildPreSaveSummary(const Services::ParityScanReport &report,
                    const std::string &map_name,
                    std::string format_summary) {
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

Services::MapParityValidator &
MapParityValidatorController::getValidator() noexcept {
  return ctx_.validator ? *ctx_.validator : owned_validator_;
}

const Services::MapParityValidator &
MapParityValidatorController::getValidator() const noexcept {
  return ctx_.validator ? *ctx_.validator : owned_validator_;
}

UI::MapParityValidatorDialog &
MapParityValidatorController::getDialog() noexcept {
  return ctx_.dialog ? *ctx_.dialog : owned_dialog_;
}

const UI::MapParityValidatorDialog &
MapParityValidatorController::getDialog() const noexcept {
  return ctx_.dialog ? *ctx_.dialog : owned_dialog_;
}

const Domain::ItemDefinitionStore *
MapParityValidatorController::resolveCatalog() const noexcept {
  if (ctx_.client_data) {
    return &ctx_.client_data->getItemDefinitionStore();
  }
  return ctx_.catalog;
}

uint64_t MapParityValidatorController::resolveCatalogEpoch() const noexcept {
  if (ctx_.client_data) {
    return ctx_.client_data->getCatalogEpoch();
  }
  return ctx_.catalog_epoch;
}

void MapParityValidatorController::emitNotification(
    Core::NotificationLevel level, std::string_view message) const {
  if (ctx_.on_notify) {
    ctx_.on_notify(level, message);
    return;
  }
  if (ctx_.use_toast_fallback && ImGui::GetCurrentContext() != nullptr) {
    showNotification(mapToToastType(level), message);
  }
}

void MapParityValidatorController::cancelPendingSaveGate() noexcept {
  pending_save_callback_ = nullptr;
  getDialog().closePreSaveGate();
}

void MapParityValidatorController::bindContext(Context ctx) {
  const bool session_changed =
      (ctx.session_id != bound_session_id_) || (ctx.map != ctx_.map);
  if (session_changed) {
    cancelPendingSaveGate();
    if (ctx.dialog != ctx_.dialog && ctx_.dialog != nullptr) {
      ctx_.dialog->reset();
    }
  }

  ctx_ = std::move(ctx);
  bound_session_id_ = ctx_.session_id;

  if (session_changed) {
    getDialog().reset();
    if (!ctx_.map) {
      getValidator().clearCache();
    } else if (getDialog().isOpen()) {
      (void)rescan();
    }
  }
}

void MapParityValidatorController::detachSession(
    SessionID session_id) noexcept {
  if (session_id != 0u && bound_session_id_ == session_id) {
    clearContext();
  }
}

void MapParityValidatorController::clearContext() noexcept {
  cancelPendingSaveGate();
  getDialog().reset();
  getDialog().close();
  getValidator().clearCache();
  ctx_ = Context{};
  bound_session_id_ = 0u;
}

void MapParityValidatorController::open() {
  getDialog().open();
  if (ctx_.map) {
    (void)rescan();
  }
}

void MapParityValidatorController::close() noexcept { getDialog().close(); }

bool MapParityValidatorController::isOpen() const noexcept {
  return getDialog().isOpen();
}

bool MapParityValidatorController::isPreSaveGateOpen() const noexcept {
  return getDialog().isPreSaveGateOpen();
}

const Services::ParityScanReport &MapParityValidatorController::rescan() {
  auto &validator = getValidator();
  if (!ctx_.map) {
    validator.clearCache();
    return validator.getLastReport();
  }
  return validator.scan(*ctx_.map, resolveCatalog(), resolveCatalogEpoch(),
                        ctx_.client_version);
}

const Services::ParityScanReport &
MapParityValidatorController::getLastReport() const noexcept {
  return getValidator().getLastReport();
}

void MapParityValidatorController::notifyFixApplied(
    const Services::ParityFixResult &result, std::string_view success_message) {
  if (ctx_.on_map_mutated) {
    ctx_.on_map_mutated(result.affected_positions,
                        result.map_properties_changed);
  }
  (void)rescan();
  emitNotification(Core::NotificationLevel::Success, success_message);
}

Services::ParityFixResult
MapParityValidatorController::fixIssue(uint32_t issue_id) {
  Services::ParityFixResult empty{};
  if (!ctx_.map || issue_id == 0u) {
    return empty;
  }

  auto &validator = getValidator();
  if (validator.getCachedMap() != ctx_.map) {
    (void)rescan();
  }

  const auto &issues = validator.getLastReport().issues;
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
  const auto &ver = ctx_.map->getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      ctx_.map->getFormatProfile(), ctx_.client_version,
      ver.items_major_version, ver.items_minor_version);

  const Services::ParityFixResult res = validator.fixIssue(
      *ctx_.map, resolveCatalog(), rules, target_copy, ctx_.history);
  if (res.anyChanged()) {
    notifyFixApplied(
        res, std::format("Fixed parity issue: {} (Ctrl+Z to undo).",
                         Services::parityRuleLabel(target_copy.rule)));
  } else {
    emitNotification(Core::NotificationLevel::Info,
                     "No changes were needed for this parity issue.");
  }
  return res;
}

Services::ParityFixResult MapParityValidatorController::fixAllSafe() {
  Services::ParityFixResult empty{};
  if (!ctx_.map) {
    return empty;
  }

  auto &validator = getValidator();
  if (validator.getCachedMap() != ctx_.map) {
    (void)rescan();
  }

  const auto &ver = ctx_.map->getVersion();
  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      ctx_.map->getFormatProfile(), ctx_.client_version,
      ver.items_major_version, ver.items_minor_version);

  const Services::ParityFixResult res = validator.fixAllSafe(
      *ctx_.map, resolveCatalog(), rules, validator.getLastReport().issues,
      ctx_.history);
  if (res.anyChanged()) {
    notifyFixApplied(
        res, std::format("Fixed {} parity issue(s) (Ctrl+Z to undo).",
                         res.issues_fixed));
  } else {
    emitNotification(Core::NotificationLevel::Info,
                     "No auto-fixable parity issues found.");
  }
  return res;
}

SaveGateOutcome MapParityValidatorController::requestSaveWithParityGate(
    std::function<void()> on_proceed_save) {
  if (!ctx_.map) {
    return SaveGateOutcome::NoActiveMap;
  }

  cancelPendingSaveGate();
  const Services::ParityScanReport &report = rescan();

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

  pending_save_callback_ = std::move(on_proceed_save);
  const std::string display_name =
      !ctx_.map_name.empty() ? ctx_.map_name : ctx_.map->getName();
  getDialog().openPreSaveGate(buildPreSaveSummary(
      report, display_name,
      buildFormatSummary(ctx_.map, ctx_.client_version)));
  return SaveGateOutcome::BlockedForReview;
}

void MapParityValidatorController::handlePreSaveGateResult(
    UI::PreSaveGateResult result) {
  switch (result) {
  case UI::PreSaveGateResult::None:
    return;
  case UI::PreSaveGateResult::ReviewIssues:
    pending_save_callback_ = nullptr;
    open();
    return;
  case UI::PreSaveGateResult::SaveAnyway: {
    auto proceed = std::exchange(pending_save_callback_, nullptr);
    if (proceed) {
      proceed();
    }
    return;
  }
  case UI::PreSaveGateResult::Cancel:
    pending_save_callback_ = nullptr;
    return;
  }
}

void MapParityValidatorController::render() {
  auto &dialog = getDialog();
  if (dialog.isOpen()) {
    if (ctx_.map && getValidator().getCachedMap() != ctx_.map) {
      (void)rescan();
    }

    UI::ParityValidatorViewModel vm;
    vm.has_map = (ctx_.map != nullptr);
    vm.map_name = !ctx_.map_name.empty()
                      ? ctx_.map_name
                      : (ctx_.map ? ctx_.map->getName() : std::string{});
    vm.format_summary = buildFormatSummary(ctx_.map, ctx_.client_version);
    vm.report = ctx_.map ? &getLastReport() : nullptr;
    vm.show_parity_overlay =
        ctx_.view_settings ? ctx_.view_settings->show_parity_warnings : true;

    UI::ParityValidatorCallbacks cbs{
        .on_rescan = [this]() { (void)rescan(); },
        .on_fix_issue = [this](uint32_t issue_id) { (void)fixIssue(issue_id); },
        .on_fix_all_safe = [this]() { (void)fixAllSafe(); },
        .on_jump_to_pos =
            [this](const Domain::Position &pos) {
              if (ctx_.on_jump_to_pos) {
                ctx_.on_jump_to_pos(pos);
              }
            },
        .on_toggle_parity_overlay =
            [this](bool enabled) {
              if (ctx_.view_settings) {
                ctx_.view_settings->show_parity_warnings = enabled;
              }
            },
        .on_close = [this]() { close(); },
    };
    dialog.render(vm, cbs);
  }

  const UI::PreSaveGateResult gate_result = dialog.renderPreSaveGateModal();
  if (gate_result != UI::PreSaveGateResult::None) {
    handlePreSaveGateResult(gate_result);
  }
}

std::string MapParityValidatorController::buildFormatSummary(
    const Domain::ChunkedMap *map, const Domain::ClientVersion *client) {
  if (!map) {
    return {};
  }
  const auto &profile = map->getFormatProfile();
  const auto &ver = map->getVersion();
  const std::string_view family =
      Domain::serverFamilyDisplayName(profile.server_family);

  std::string out;
  if (client && !client->getName().empty()) {
    out = std::format("{} ({})", family, client->getName());
  } else {
    out = std::string(family);
  }

  if (profile.container_format == Domain::MapContainerFormat::Sec) {
    out += " | SEC";
  } else {
    out += std::format(" | OTBM v{} | Items {}.{}",
                       Domain::toDisplayOtbmVersion(profile.otbm_version),
                       ver.items_major_version, ver.items_minor_version);
  }

  if (profile.server_family == Domain::ServerFamily::Canary &&
      profile.use_attribute_map) {
    out += " | AttrMap 128";
  }
  if (profile.compress_gzip) {
    out += " | GZIP";
  }
  return out;
}

} // namespace MapEditor::Presentation
