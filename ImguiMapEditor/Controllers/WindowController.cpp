#include "Controllers/WindowController.h"
#include "Core/Config.h"

namespace MapEditor::Core {

bool WindowController::initialize(const Services::ConfigService& config) {
    int width = config.getWindowWidth();
    int height = config.getWindowHeight();

    if (width <= 0) {
        width = Config::Window::DEFAULT_WIDTH;
    }
    if (height <= 0) {
        height = Config::Window::DEFAULT_HEIGHT;
    }

    if (!window_.initialize(width, height, "Tibia Map Editor")) {
        return false;
    }

    if (config.getWindowMaximized()) {
        window_.setMaximized(true);
    }

    return true;
}

void WindowController::saveState(Services::ConfigService& config) const {
    int width = 0;
    int height = 0;
    const bool is_maximized = window_.isMaximized();

    window_.getSize(width, height);
    config.setWindowState(width, height, is_maximized);
}

void WindowController::shutdown() {
    window_.shutdown();
}

bool WindowController::update() {
    window_.pollEvents();
    return true;
}

} // namespace MapEditor::Core
