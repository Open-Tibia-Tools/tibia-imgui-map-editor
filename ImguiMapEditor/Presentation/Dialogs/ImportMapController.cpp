#include "ImportMapController.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderState.h"
#include "Services/ClientDataService.h"
#include <format>

namespace MapEditor::Presentation {

void ImportMapController::processResult(const Context &ctx) {
  if (!ctx.dialog || !ctx.tab_manager)
    return;

  auto result = ctx.dialog->render();
  if (result != UI::ImportMapDialog::Result::Confirmed)
    return;

  const auto &options = ctx.dialog->getOptions();
  auto *import_session = ctx.tab_manager->getActiveSession();

  if (!import_session) {
    spdlog::warn("Import failed: no active session");
    return;
  }

  auto read_result = IO::OtbmReader::read(
      options.source_path,
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr);

  if (!read_result.success) {
    showError(std::string("Failed to read source map: ") + read_result.error);
    return;
  }

  Services::MapMergeService::MergeOptions merge_opts;
  merge_opts.offset = options.offset;
  merge_opts.overwrite_existing = options.overwrite_existing;

  auto merge_result =
      merge_service_.merge(*import_session, *read_result.map, merge_opts);

  if (merge_result.success) {
    if (merge_result.tiles_merged > 0) {
      import_session->invalidateUniquenessIndex();
      showSuccess(
          std::format("Imported {} tiles", merge_result.tiles_merged));
      if (ctx.rendering_manager && import_session) {
        if (auto *state = ctx.rendering_manager->getRenderState(
                import_session->getID())) {
          state->invalidateAll();
        }
      }
    } else if (merge_result.tiles_skipped > 0) {
      showInfo(std::format("No tiles imported ({} skipped out of bounds)",
                           merge_result.tiles_skipped));
    } else {
      showInfo("No tiles imported (source map is empty)");
    }
  } else {
    showError(std::format("Import failed: {}", merge_result.error));
  }
}

} // namespace MapEditor::Presentation
