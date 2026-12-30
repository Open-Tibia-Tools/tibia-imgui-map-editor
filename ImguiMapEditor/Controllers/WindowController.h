#pragma once

#include "Platform/SdlWindow.h"
#include "Services/ConfigService.h"

namespace MapEditor::Core {

/**
 * Controller for the main application window.
 * Handles window initialization, configuration persistence, and event polling.
 */
class WindowController {
public:
    WindowController() = default;

    WindowController(const WindowController&) = delete;
    WindowController& operator=(const WindowController&) = delete;

    /**
     * Initialize the window using configuration settings.
     * @return true if successful
     */
    bool initialize(const Services::ConfigService& config);

    /**
     * Save window state (size, maximized) to configuration.
     */
    void saveState(Services::ConfigService& config) const;

    /**
     * Shut down the window logic.
     */
    void shutdown();

    /**
     * Process window/input events.
     * @return true to continue rendering the frame.
     */
    bool update();

    /**
     * Get the underlying SDL window wrapper.
     */
    Platform::SdlWindow& getWindow() { return window_; }
    const Platform::SdlWindow& getWindow() const { return window_; }

    /**
     * Check whether the underlying native SDL window has been destroyed.
     */
    [[nodiscard]] bool isWindowDestroyed() const noexcept {
        return window_.isWindowDestroyed();
    }

private:
    Platform::SdlWindow window_;
};

} // namespace MapEditor::Core
