#include "ExportMinimapController.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Map/MinimapExportService.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace MapEditor::Presentation {

void ExportMinimapController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
  }

  if (confirmed_export_opts_.has_value()) {
    const auto opts = std::move(*confirmed_export_opts_);
    const uint64_t confirmed_sid = confirmed_export_session_id_;
    confirmed_export_opts_.reset();
    confirmed_export_session_id_ = 0u;
    if (confirmed_sid != 0u && ctx.session_id != confirmed_sid) {
      return;
    }
    if (ctx.map) {
      executeExport(ctx, opts);
    } else {
      ctx.dialog->setStatus("No active map loaded.", true);
    }
  }

  const auto result = ctx.dialog->render(ctx.map);
  if (result == UI::ExportMinimapDialog::Result::Cancelled) {
    cancelPending();
    return;
  }
  if (result != UI::ExportMinimapDialog::Result::Export) {
    return;
  }
  if (!ctx.map) {
    ctx.dialog->setStatus("No active map loaded.", true);
    return;
  }

  const auto opts = ctx.dialog->getOptions();
  const auto existing =
      Services::MinimapExportService::collectExistingOutputPaths(*ctx.map, opts);
  if (!existing.empty() && ctx.feedback) {
    constexpr size_t kMaxListedPaths = 32u;
    std::vector<std::string> details;
    const size_t shown = std::min(existing.size(), kMaxListedPaths);
    details.reserve(shown + (existing.size() > kMaxListedPaths ? 1u : 0u));
    for (size_t i = 0; i < shown; ++i) {
      details.push_back(Utils::fromUtf8Path(existing[i]));
    }
    if (existing.size() > kMaxListedPaths) {
      details.push_back(
          std::format("... and {} more file(s)", existing.size() - kMaxListedPaths));
    }

    const uint64_t origin_sid = ctx.session_id;
    Core::UserFeedback::requestConfirmChoice(
        *ctx.feedback,
        Core::UserFeedback::ConfirmChoiceSpec{
            .severity = Core::UserFeedback::Severity::Warning,
            .priority = Core::UserFeedback::ModalPriority::Front,
            .title = "Overwrite Existing Files",
            .message = std::format(
                "{} output file(s) already exist in the target folder.\n\n"
                "Overwrite existing minimap files?",
                existing.size()),
            .details = std::move(details),
            .source = "MinimapExport",
            .scope_session_id =
                origin_sid != 0u ? std::optional<uint64_t>{origin_sid}
                                 : std::nullopt,
            .owner_token = feedback_owner_.token(),
            .confirm_label = "Overwrite",
            .confirm_icon = ICON_FA_FLOPPY_DISK,
            .confirm_emphasis =
                Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
            .on_confirm =
                [this, origin_sid, opts]() {
                  confirmed_export_opts_ = opts;
                  confirmed_export_session_id_ = origin_sid;
                },
            .cancel_icon = ICON_FA_XMARK,
        });
    return;
  }

  executeExport(ctx, opts);
}

void ExportMinimapController::executeExport(
    const Context &ctx, const Services::MinimapExportOptions &opts) {
  if (!ctx.map) {
    return;
  }

  if (!ctx.operation_runner) {
    constexpr const char *kErr = "Operation runner is unavailable.";
    if (ctx.dialog) {
      ctx.dialog->setStatus(kErr, true);
    }
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "MinimapExport",
        "Minimap Export Failed", kErr);
    return;
  }

  const Domain::ChunkedMap *const_map = ctx.map;
  const Services::ClientDataService *client_data = ctx.client_data;
  auto shared_res = std::make_shared<Services::MinimapExportResult>();
  Context main_ctx = ctx;

  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Exporting Minimap",
          .initial_stage = "Preparing minimap export...",
          .cancellable = true,
          .determinate = true,
          .lock_session_id =
              ctx.session_id != 0u ? std::optional<uint64_t>{ctx.session_id}
                                   : std::nullopt,
          .owner_token = feedback_owner_.token(),
          .worker =
              [const_map, client_data, opts, shared_res](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            *shared_res = Services::MinimapExportService::exportMap(
                *const_map, client_data, opts, &reporter);
            if (shared_res->success) {
              return Core::UserFeedback::JobState::Completed;
            }
            if (shared_res->cancelled || reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, main_ctx, opts,
               shared_res](Core::UserFeedback::JobState final_state) {
                if (!shared_res->success &&
                    (final_state == Core::UserFeedback::JobState::Cancelled ||
                     shared_res->cancelled)) {
                  if (main_ctx.feedback) {
                    Core::UserFeedback::postStatusOrLog(
                        main_ctx.feedback, Core::UserFeedback::Severity::Info,
                        "MinimapExport", "Minimap export cancelled.");
                  }
                  return;
                }
                finishExportResult(main_ctx, opts, *shared_res);
              },
      });
  if (!started) {
    constexpr const char *kBusy =
        "Cannot export minimap while another operation is in progress.";
    if (ctx.dialog) {
      ctx.dialog->setStatus(kBusy, true);
    }
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Warning, "MinimapExport",
        kBusy);
  }
}

void ExportMinimapController::finishExportResult(
    const Context &ctx, const Services::MinimapExportOptions &opts,
    const Services::MinimapExportResult &export_res) {
  if (!export_res.success) {
    if (ctx.dialog) {
      ctx.dialog->setStatus(export_res.error, true);
    }
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "MinimapExport",
        std::format("Minimap export failed: {}", export_res.error));
    return;
  }

  const std::string output_dir_utf8 = Utils::fromUtf8Path(opts.output_dir);
  if (ctx.app_settings) {
    ctx.app_settings->minimapExportDir = output_dir_utf8;
    if (ctx.config) {
      ctx.app_settings->saveToConfig(*ctx.config);
      ctx.config->save();
    }
  }

  Core::UserFeedback::postStatusOrLog(
      ctx.feedback, Core::UserFeedback::Severity::Success, "MinimapExport",
      std::format("Exported {} minimap file(s) to {}", export_res.files_written,
                  output_dir_utf8));
  if (ctx.dialog) {
    ctx.dialog->close();
  }
}

} // namespace MapEditor::Presentation
