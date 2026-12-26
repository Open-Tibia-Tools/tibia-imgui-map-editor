#pragma once

#include "IWindow.h"
#include <memory>

struct GLFWcursor;

namespace MapEditor {
namespace Platform {

/**
 * ImGui backend initialization, single-owner DPI scaling, and shutdown.
 *
 * Separates ImGui platform/renderer backend setup from Application.
 */
class ImGuiBackend {
public:
    ImGuiBackend();
    ~ImGuiBackend();

    // Non-copyable
    ImGuiBackend(const ImGuiBackend&) = delete;
    ImGuiBackend& operator=(const ImGuiBackend&) = delete;

    /**
     * Initialize ImGui with GLFW and OpenGL3 backends.
     * @param window The platform window to attach to
     * @param ini_path Optional path to imgui.ini file (must be stable pointer)
     * @return true if successful
     */
    bool initialize(IWindow& window, const char* ini_path = nullptr);

    /**
     * Shutdown ImGui backends.
     */
    void shutdown();

    /**
     * Begin a new ImGui frame (syncs monitor DPI scaling before ImGui::NewFrame).
     */
    void newFrame();

    /**
     * Render ImGui draw data.
     */
    void renderDrawData();

    /**
     * Temporarily override the OS mouse cursor with a native crosshair
     * (e.g. during map-canvas Teleport "Pick from map" mode) without fighting
     * ImGui's own cursor management.
     */
    void setCrosshairCursorOverride(bool active);

    [[nodiscard]] bool isInitialized() const { return initialized_; }
    [[nodiscard]] float getDpiScale() const { return dpi_scale_; }

private:
    struct DpiScaleState;

    void syncDpiScale();
    void syncBaseFontSize();
    void applyDpiScale(float scale);

    void* native_window_ = nullptr;
    GLFWcursor* crosshair_cursor_ = nullptr;
    float dpi_scale_ = 1.0f;
    std::unique_ptr<DpiScaleState> dpi_state_;
    bool initialized_ = false;
    bool crosshair_override_active_ = false;
};

} // namespace Platform
} // namespace MapEditor
