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
    int width = config.getWindowWidth();
    int height = config.getWindowHeight();
    const bool is_maximized = window_.isMaximized();

    if (!is_maximized) {
        int live_w = 0;
        int live_h = 0;
        window_.getSize(live_w, live_h);
        if (live_w > 0 && live_h > 0) {
            width = live_w;
            height = live_h;
        }
    }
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
