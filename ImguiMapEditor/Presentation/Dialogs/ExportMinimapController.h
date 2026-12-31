#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Services/Map/MinimapExportService.h"
#include <cstdint>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
struct AppSettings;
class ClientDataService;
class ConfigService;
} // namespace MapEditor::Services

namespace MapEditor::UI {
class ExportMinimapDialog;
}

namespace MapEditor::Presentation {

class ExportMinimapController {
public:
  struct Context {
    uint64_t session_id = 0;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::ConfigService *config = nullptr;
    UI::ExportMinimapDialog *dialog = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Core::UserFeedback::IOperationRunner *operation_runner = nullptr;
  };

  void processResult(const Context &ctx);
  void cancelPending() noexcept { feedback_owner_.cancelPending(); }

private:
  void executeExport(const Context &ctx,
                     const Services::MinimapExportOptions &opts);
  void finishExportResult(const Context &ctx,
                          const Services::MinimapExportOptions &opts,
                          const Services::MinimapExportResult &export_res);

  Core::ScopedOwner feedback_owner_;
};

} // namespace MapEditor::Presentation
