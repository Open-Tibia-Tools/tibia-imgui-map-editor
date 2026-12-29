#pragma once

#include "Core/ThemeType.h"
#include "Platform/IWindow.h"
#include <cstdint>

struct SDL_Cursor;
struct SDL_GPUCommandBuffer;
struct SDL_GPURenderPass;

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::Platform {

/**
 * ImGui backend initialization, single-owner DPI/theme scaling, and shutdown.
 */
class ImGuiBackend {
public:
    ImGuiBackend();
    ~ImGuiBackend();

    ImGuiBackend(const ImGuiBackend&) = delete;
    ImGuiBackend& operator=(const ImGuiBackend&) = delete;

    /**
     * Initialize ImGui with SDL3 and SDL_GPU3 backends.
     * @param window The platform window to attach to
     * @param gpu_device Initialized SDL_GPU device
     * @param ini_path Optional path to imgui.ini file (must be stable pointer)
     * @return true if successful
     */
    bool initialize(IWindow& window, Rendering::GpuDevice& gpu_device,
                    const char* ini_path = nullptr);

    /**
     * Shutdown ImGui backends.
     */
    void shutdown();

    /**
     * Begin a new ImGui frame (syncs DPI/theme scaling before ImGui::NewFrame).
     */
    void newFrame();

    /**
     * Upload ImGui vertex/index buffers and pending font/texture updates
     * before beginning the swapchain render pass.
     */
    void prepareDrawData(SDL_GPUCommandBuffer* cmd);

    /**
     * Record ImGui draw commands into an active swapchain render pass.
     */
    void renderDrawData(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* render_pass);

    /**
     * Update and render secondary platform viewports when enabled.
     */
    void renderPlatformWindows();

    /**
     * Set active editor theme and bump theme epoch so style metrics/colors
     * are cleanly rebuilt and scaled on the next frame.
     */
    void setTheme(ThemeType theme);

    /**
     * Temporarily override the OS mouse cursor with a native crosshair
     * without fighting ImGui's own cursor management.
     */
    void setCrosshairCursorOverride(bool active);

    [[nodiscard]] bool isInitialized() const { return initialized_; }
    [[nodiscard]] float getDpiScale() const { return dpi_scale_; }

private:
    void syncDpiScale();
    void syncBaseFontSize();
    void applyStyleAndScale(float ui_scale);

    IWindow* window_ = nullptr;
    SDL_Cursor* crosshair_cursor_ = nullptr;
    ThemeType theme_ = ThemeType::DocumentDark;
    uint64_t theme_epoch_ = 1;
    uint64_t applied_theme_epoch_ = 0;
    float dpi_scale_ = 1.0f;
    bool initialized_ = false;
    bool style_initialized_ = false;
    bool crosshair_override_active_ = false;
};

} // namespace MapEditor::Platform
