#include "AppStateManager.h"
#include <array>
#include <spdlog/spdlog.h>

namespace MapEditor {

void AppStateManager::transition(State new_state) {
    if (new_state == current_state_) {
        return;
    }

    static constexpr std::array<const char*, 2> state_names = {
        "Startup", "Editor"};
    spdlog::info("AppStateManager: {} -> {}",
                 state_names[static_cast<size_t>(current_state_)],
                 state_names[static_cast<size_t>(new_state)]);

    current_state_ = new_state;
}

} // namespace MapEditor
