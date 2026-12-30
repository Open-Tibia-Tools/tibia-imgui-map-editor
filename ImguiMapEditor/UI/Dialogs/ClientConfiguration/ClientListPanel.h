#pragma once

#include <cstdint>
#include <optional>

namespace MapEditor {
namespace Services::ClientConfig {
class IClientConfigEditorModel;
} // namespace Services::ClientConfig

namespace UI {

struct ClientListActions {
    bool added_client = false;
    bool request_import = false;
    std::optional<uint32_t> request_duplicate;
    std::optional<uint32_t> request_export;
    std::optional<uint32_t> request_delete;
};

class ClientListPanel {
public:
    void requestScrollToSelected() { scroll_to_selected_ = true; }
    ClientListActions render(Services::ClientConfig::IClientConfigEditorModel& model,
                             float panel_width,
                             bool file_dialog_available = true);

private:
    bool scroll_to_selected_ = false;
};

} // namespace UI
} // namespace MapEditor
