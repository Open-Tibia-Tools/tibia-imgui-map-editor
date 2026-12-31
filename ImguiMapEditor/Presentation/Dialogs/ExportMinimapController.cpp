#include "ExportMinimapController.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Map/MinimapExportService.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor::Presentation {

void ExportMinimapController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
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

  executeExport(ctx, ctx.dialog->getOptions());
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
          .session_id =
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
