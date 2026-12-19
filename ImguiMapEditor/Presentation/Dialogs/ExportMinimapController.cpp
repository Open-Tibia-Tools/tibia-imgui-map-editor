#include "ExportMinimapController.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Map/MinimapExportService.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include <format>

namespace MapEditor::Presentation {

void ExportMinimapController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
  }
  const auto result = ctx.dialog->render(ctx.map);
  if (result != UI::ExportMinimapDialog::Result::Export) {
    return;
  }
  if (!ctx.map) {
    ctx.dialog->setStatus("No active map loaded.", true);
    return;
  }

  const auto &opts = ctx.dialog->getOptions();
  const auto export_res =
      Services::MinimapExportService::exportMap(*ctx.map, ctx.client_data, opts);
  if (!export_res.success) {
    ctx.dialog->setStatus(export_res.error, true);
    showError("Minimap export failed: " + export_res.error);
    return;
  }

  if (ctx.app_settings) {
    ctx.app_settings->minimapExportDir = opts.output_dir.string();
    if (ctx.config) {
      ctx.app_settings->saveToConfig(*ctx.config);
      ctx.config->save();
    }
  }

  const std::string msg =
      std::format("Exported {} file(s) to {}", export_res.files_written,
                  opts.output_dir.string());
  showSuccess(msg);
  ctx.dialog->close();
}

} // namespace MapEditor::Presentation
