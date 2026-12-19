#pragma once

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
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::AppSettings *app_settings = nullptr;
    Services::ConfigService *config = nullptr;
    UI::ExportMinimapDialog *dialog = nullptr;
  };

  void processResult(const Context &ctx);
};

} // namespace MapEditor::Presentation
