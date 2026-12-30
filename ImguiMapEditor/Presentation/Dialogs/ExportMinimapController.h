#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Services/Map/MinimapExportService.h"
#include <cstdint>
#include <optional>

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
  void cancelPending() noexcept {
    feedback_owner_.cancelPending();
    confirmed_export_opts_.reset();
    confirmed_export_session_id_ = 0u;
  }

private:
  void executeExport(const Context &ctx,
                     const Services::MinimapExportOptions &opts);
  void finishExportResult(const Context &ctx,
                          const Services::MinimapExportOptions &opts,
                          const Services::MinimapExportResult &export_res);

  Core::UserFeedback::ScopedFeedbackOwner feedback_owner_;
  std::optional<Services::MinimapExportOptions> confirmed_export_opts_;
  uint64_t confirmed_export_session_id_ = 0u;
};

} // namespace MapEditor::Presentation
