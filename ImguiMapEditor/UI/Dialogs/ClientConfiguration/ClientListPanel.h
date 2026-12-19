#pragma once

#include <cstdint>
#include <optional>

namespace MapEditor {
namespace Presentation {
class ClientConfigurationController;
} // namespace Presentation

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
    ClientListActions render(Presentation::ClientConfigurationController& controller,
                             float panel_width);

private:
    bool scroll_to_selected_ = false;
};

} // namespace UI
} // namespace MapEditor
