#pragma once

#include "Core/ThemeType.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct ImDrawCmd;
struct ImDrawList;
struct ImFont;
struct SDL_Cursor;

namespace MapEditor::Rendering {
class GpuDevice;
class GpuFrameContext;
}

namespace MapEditor::Platform {

class SdlWindow;

using ImGuiDrawCallback = void (*)(const ImDrawList*, const ImDrawCmd*);

/**
 * Dependency-injected configuration and UI hooks for ImGuiBackend.
 * Keeps Platform/ strictly decoupled from Services/ and UI/.
 */
struct ImGuiBackendConfig {
    /// Optional path to imgui.ini file (owned by ImGuiBackend once initialized).
    std::string ini_path;

    /// Ordered bundled font directories searched before OS system font paths.
    std::vector<std::filesystem::path> font_search_dirs;

    /// Reference font size in points used when rasterizing UI fonts.
    float reference_font_size = 15.0f;

    /// Called right after ImGui::CreateContext() so the host can attach per-context data.
    std::function<void()> on_context_created;

    /// Called right before ImGui::DestroyContext() (including init rollback and shutdown).
    std::function<void()> on_context_destroying;

    /// Applies editor theme colors/metrics to the active ImGuiStyle.
    std::function<void(ThemeType)> apply_theme;

    /// Returns the active context's desired base font size in points.
    std::function<float()> get_base_font_size;

    /// Publishes (or clears on shutdown) the loaded bold ImFont* for the context.
    std::function<void(ImFont*)> set_bold_font;

    /// Publishes (or clears on shutdown) backend nearest-sampler draw callbacks.
    std::function<void(ImGuiDrawCallback set_nearest,
                       ImGuiDrawCallback reset_render_state)>
        set_sampler_callbacks;
};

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
     * @param config Optional paths and UI integration hooks
     * @return true if successful
     */
    bool initialize(SdlWindow& window, Rendering::GpuDevice& gpu_device,
                    ImGuiBackendConfig config = {});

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
    void prepareDrawData(Rendering::GpuFrameContext& frame_ctx);

    /**
     * Record ImGui draw commands into an active swapchain render pass.
     */
    void renderDrawData(Rendering::GpuFrameContext& frame_ctx);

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

private:
    struct Hooks {
        std::function<void()> on_context_destroying;
        std::function<void(ThemeType)> apply_theme;
        std::function<float()> get_base_font_size;
        std::function<void(ImFont*)> set_bold_font;
        std::function<void(ImGuiDrawCallback, ImGuiDrawCallback)> set_sampler_callbacks;
    };

    [[nodiscard]] float resolveBaseFontSize() const;
    void syncDpiScale();
    void syncBaseFontSize();
    void applyStyleAndScale(float ui_scale);

    SdlWindow* window_ = nullptr;
    SDL_Cursor* crosshair_cursor_ = nullptr;
    std::string ini_path_;
    Hooks hooks_;
    ThemeType theme_ = ThemeType::DocumentDark;
    uint64_t theme_epoch_ = 1;
    uint64_t applied_theme_epoch_ = 0;
    float reference_font_size_ = 15.0f;
    float dpi_scale_ = 1.0f;
    bool initialized_ = false;
    bool style_initialized_ = false;
    bool crosshair_override_active_ = false;
};

} // namespace MapEditor::Platform
