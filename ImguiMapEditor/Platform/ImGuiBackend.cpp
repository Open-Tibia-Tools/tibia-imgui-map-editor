#include "ImGuiBackend.h"
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <spdlog/spdlog.h>
#include "Services/StoragePaths.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#if !defined(IMGUI_VERSION_NUM) || IMGUI_VERSION_NUM < 19200
#  error "ImGuiBackend DPI scaling requires Dear ImGui 1.92.0 or newer."
#endif

namespace MapEditor {
namespace Platform {

namespace {

constexpr float kMinDpiScale = 0.75f;
constexpr float kMaxDpiScale = 4.0f;
constexpr float kScaleEpsilon = 1e-3f;
constexpr float kReferenceFontSize = UI::Typography::DEFAULT_BASE_SIZE;
// Matches Tibia / OTClientV8 verdana-11px-rounded & REDUX-WX 11px EM Verdana Bold:
// verdanab.ttf has (ascent - descent) / unitsPerEm = 2489 / 2048 = 1.21533, so
// 11.1px EM == 13.5px in ImGui's ScaleForPixelHeight (Role::Small 13px * 1.0385).
constexpr float kBoldHudExtraSizeScale = 13.5f / 13.0f;
constexpr float kBoldHudRasterizerMultiply = 1.40f;

[[nodiscard]] std::string pathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path findFirstRegularFile(
    const std::vector<std::filesystem::path>& candidates) {
    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        ec.clear();
    }
    return {};
}

[[nodiscard]] std::filesystem::path safeCurrentPath() {
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : cwd;
}

#ifdef _WIN32
[[nodiscard]] std::filesystem::path getWinDirPath() {
#if defined(_MSC_VER)
    wchar_t* raw = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&raw, &len, L"WINDIR") == 0 && raw != nullptr) {
        std::filesystem::path result(raw);
        std::free(raw);
        if (!result.empty()) {
            return result;
        }
    }
#else
    if (const char* raw = std::getenv("WINDIR"); raw != nullptr && raw[0] != '\0') {
        return std::filesystem::path(raw);
    }
#endif
    return {};
}
#endif

[[nodiscard]] std::filesystem::path findBundledFontPath(const char* filename) {
    std::vector<std::filesystem::path> candidates;
    const auto exe_dir = Services::StoragePaths::getExecutableDir();
    const auto cwd = safeCurrentPath();
    const auto bundled_data = Services::StoragePaths::getBundledDataDir();

    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "fonts" / filename);
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "fonts" / filename);
    }
    if (!bundled_data.empty()) {
        candidates.push_back(bundled_data / "fonts" / filename);
    }
    return findFirstRegularFile(candidates);
}

[[nodiscard]] std::filesystem::path findVerdanaFontPath() {
    std::vector<std::filesystem::path> candidates;
    const auto exe_dir = Services::StoragePaths::getExecutableDir();
    const auto cwd = safeCurrentPath();
    const auto bundled_data = Services::StoragePaths::getBundledDataDir();

    // 1. Bundled: data/fonts/verdana.ttf (relative to exe dir, CWD, and bundled data dir)
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "fonts" / "verdana.ttf");
        candidates.push_back(exe_dir / "data" / "fonts" / "Verdana.ttf");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "fonts" / "verdana.ttf");
        candidates.push_back(cwd / "data" / "fonts" / "Verdana.ttf");
    }
    if (!bundled_data.empty()) {
        candidates.push_back(bundled_data / "fonts" / "verdana.ttf");
        candidates.push_back(bundled_data / "fonts" / "Verdana.ttf");
    }

    // 2-4. OS standard Verdana locations
#ifdef _WIN32
    candidates.emplace_back(R"(C:\Windows\Fonts\verdana.ttf)");
    if (const auto windir = getWinDirPath(); !windir.empty()) {
        candidates.push_back(windir / "Fonts" / "verdana.ttf");
    }
#elif defined(__APPLE__)
    candidates.emplace_back("/System/Library/Fonts/Supplemental/Verdana.ttf");
    candidates.emplace_back("/Library/Fonts/Verdana.ttf");
#else
    candidates.emplace_back("/usr/share/fonts/truetype/msttcorefonts/Verdana.ttf");
    candidates.emplace_back("/usr/share/fonts/truetype/msttcorefonts/verdana.ttf");
    candidates.emplace_back("/usr/share/fonts/TTF/verdana.ttf");
    candidates.emplace_back("/usr/share/fonts/TTF/Verdana.ttf");
#endif

    return findFirstRegularFile(candidates);
}

[[nodiscard]] std::filesystem::path findVerdanaBoldFontPath() {
    std::vector<std::filesystem::path> candidates;
    const auto exe_dir = Services::StoragePaths::getExecutableDir();
    const auto cwd = safeCurrentPath();
    const auto bundled_data = Services::StoragePaths::getBundledDataDir();

    auto appendBundled = [&candidates](const std::filesystem::path& base) {
        if (base.empty()) {
            return;
        }
        candidates.push_back(base / "verdanab.ttf");
        candidates.push_back(base / "Verdana_Bold.ttf");
        candidates.push_back(base / "Verdana Bold.ttf");
    };

    if (!exe_dir.empty()) {
        appendBundled(exe_dir / "data" / "fonts");
    }
    if (!cwd.empty()) {
        appendBundled(cwd / "data" / "fonts");
    }
    if (!bundled_data.empty()) {
        appendBundled(bundled_data / "fonts");
    }

#ifdef _WIN32
    candidates.emplace_back(R"(C:\Windows\Fonts\verdanab.ttf)");
    if (const auto windir = getWinDirPath(); !windir.empty()) {
        candidates.push_back(windir / "Fonts" / "verdanab.ttf");
    }
#elif defined(__APPLE__)
    candidates.emplace_back("/System/Library/Fonts/Supplemental/Verdana Bold.ttf");
    candidates.emplace_back("/Library/Fonts/Verdana Bold.ttf");
#else
    candidates.emplace_back("/usr/share/fonts/truetype/msttcorefonts/Verdana_Bold.ttf");
    candidates.emplace_back("/usr/share/fonts/truetype/msttcorefonts/verdanab.ttf");
    candidates.emplace_back("/usr/share/fonts/TTF/verdanab.ttf");
    candidates.emplace_back("/usr/share/fonts/TTF/Verdana_Bold.ttf");
#endif

    return findFirstRegularFile(candidates);
}

[[nodiscard]] bool equalsMetric(float a, float b) {
    return a == b;
}

[[nodiscard]] bool equalsMetric(const ImVec2& a, const ImVec2& b) {
    return a.x == b.x && a.y == b.y;
}

// Visits every style metric scaled by ImGuiStyle::ScaleAllSizes() in Dear ImGui 1.93.1.
template <typename Fn>
void forEachScalableStyleMember(Fn&& fn) {
    fn(&ImGuiStyle::WindowPadding);
    fn(&ImGuiStyle::WindowRounding);
    fn(&ImGuiStyle::WindowBorderSize);
    fn(&ImGuiStyle::WindowMinSize);
    fn(&ImGuiStyle::WindowBorderHoverPadding);
    fn(&ImGuiStyle::ChildRounding);
    fn(&ImGuiStyle::ChildBorderSize);
    fn(&ImGuiStyle::PopupRounding);
    fn(&ImGuiStyle::PopupBorderSize);
    fn(&ImGuiStyle::FramePadding);
    fn(&ImGuiStyle::FrameBorderSize);
    fn(&ImGuiStyle::FrameRounding);
    fn(&ImGuiStyle::ItemSpacing);
    fn(&ImGuiStyle::ItemInnerSpacing);
    fn(&ImGuiStyle::CellPadding);
    fn(&ImGuiStyle::TouchExtraPadding);
    fn(&ImGuiStyle::IndentSpacing);
    fn(&ImGuiStyle::ColumnsMinSpacing);
    fn(&ImGuiStyle::ScrollbarSize);
    fn(&ImGuiStyle::ScrollbarRounding);
    fn(&ImGuiStyle::ScrollbarPadding);
    fn(&ImGuiStyle::GrabMinSize);
    fn(&ImGuiStyle::GrabRounding);
    fn(&ImGuiStyle::LogSliderDeadzone);
    fn(&ImGuiStyle::ImageRounding);
    fn(&ImGuiStyle::ImageBorderSize);
    fn(&ImGuiStyle::TabRounding);
    fn(&ImGuiStyle::TabBorderSize);
    fn(&ImGuiStyle::TabMinWidthBase);
    fn(&ImGuiStyle::TabMinWidthShrink);
    fn(&ImGuiStyle::TabCloseButtonMinWidthSelected);
    fn(&ImGuiStyle::TabCloseButtonMinWidthUnselected);
    fn(&ImGuiStyle::TabBarBorderSize);
    fn(&ImGuiStyle::TabBarOverlineSize);
    fn(&ImGuiStyle::TreeLinesSize);
    fn(&ImGuiStyle::TreeLinesRounding);
    fn(&ImGuiStyle::MenuItemRounding);
    fn(&ImGuiStyle::SelectableRounding);
    fn(&ImGuiStyle::DragDropTargetRounding);
    fn(&ImGuiStyle::DragDropTargetBorderSize);
    fn(&ImGuiStyle::DragDropTargetPadding);
    fn(&ImGuiStyle::ColorMarkerSize);
    fn(&ImGuiStyle::InputTextCursorSize);
    fn(&ImGuiStyle::SeparatorSize);
    fn(&ImGuiStyle::SeparatorTextBorderSize);
    fn(&ImGuiStyle::SeparatorTextPadding);
    fn(&ImGuiStyle::DockingSeparatorSize);
    fn(&ImGuiStyle::DisplayWindowPadding);
    fn(&ImGuiStyle::DisplaySafeAreaPadding);
    fn(&ImGuiStyle::MouseCursorScale);
}

[[nodiscard]] bool captureExternalStyleEdits(const ImGuiStyle& current,
                                             const ImGuiStyle& last_scaled,
                                             ImGuiStyle& base_style) {
    bool changed = false;
    forEachScalableStyleMember([&](auto member) {
        if (!equalsMetric(current.*member, last_scaled.*member)) {
            base_style.*member = current.*member;
            changed = true;
        }
    });
    return changed;
}

void restoreUnscaledMetrics(ImGuiStyle& target, const ImGuiStyle& base_style) {
    forEachScalableStyleMember([&](auto member) {
        target.*member = base_style.*member;
    });
    target._MainScale = 1.0f;
}

[[nodiscard]] float queryWindowDpiScale(GLFWwindow* window) {
    if (!window) {
        return 1.0f;
    }
    // ImGui_ImplGlfw_GetContentScaleForWindow returns 1.0f on macOS/Wayland
    // (where DisplayFramebufferScale handles HiDPI) and queries the window's
    // active monitor content scale on Windows/X11, avoiding double-scaling.
    const float raw_scale = ImGui_ImplGlfw_GetContentScaleForWindow(window);
    if (!(raw_scale > 0.0f) || !std::isfinite(raw_scale)) {
        return 1.0f;
    }
    return std::clamp(raw_scale, kMinDpiScale, kMaxDpiScale);
}

} // namespace

struct ImGuiBackend::DpiScaleState {
    ImGuiStyle base_style{};
    ImGuiStyle last_scaled_style{};
    bool style_scaled_once = false;
};

ImGuiBackend::ImGuiBackend() = default;

ImGuiBackend::~ImGuiBackend() {
    shutdown();
}

bool ImGuiBackend::initialize(IWindow& window, const char* ini_path) {
    if (initialized_) {
        return true;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    if (ImGuiContext* ctx = ImGui::GetCurrentContext()) {
        // Disable Ctrl+Tab window switcher so Ctrl+Tab Magic Wand stays clean.
        ctx->ConfigNavWindowingKeyNext = ImGuiKey_None;
        ctx->ConfigNavWindowingKeyPrev = ImGuiKey_None;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Keep editor hotkeys usable while the docked map window is focused:
    // io.WantCaptureKeyboard remains true whenever a widget is active or a
    // modal dialog is open, while HotkeyController separately guards popups
    // and visible keyboard-navigation cursor keys.
    io.ConfigNavCaptureKeyboard = false;

    // Single-owner host-managed DPI policy: ImGuiBackend exclusively owns
    // style.FontScaleDpi and style.ScaleAllSizes() from the GLFW window's
    // active monitor content scale. Keep Dear ImGui's experimental automatic
    // DPI font/viewport scaling disabled so only one owner mutates FontScaleDpi.
    io.ConfigDpiScaleFonts = false;
    io.ConfigDpiScaleViewports = false;

    // Set custom ini path if provided (must be stable pointer)
    if (ini_path && ini_path[0] != '\0') {
        io.IniFilename = ini_path;
    }

    // Set dark theme baseline (Application applies user theme right after init)
    ImGui::StyleColorsDark();

    // Setup platform/renderer backends first so ImGui_ImplGlfw_GetContentScaleForWindow
    // can inspect backend platform data (e.g. Wayland detection).
    GLFWwindow* glfw_window = static_cast<GLFWwindow*>(window.getNativeHandle());
    native_window_ = glfw_window;
    ImGui_ImplGlfw_InitForOpenGL(glfw_window, true);
    crosshair_cursor_ = glfwCreateStandardCursor(GLFW_CROSSHAIR_CURSOR);

    // Select appropriate GLSL version based on GL version
    const int gl_major = window.getGLVersionMajor();
    const int gl_minor = window.getGLVersionMinor();

    const char* glsl_version = "#version 330";
    if (gl_major >= 4 && gl_minor >= 6) {
        glsl_version = "#version 460";
    } else if (gl_major >= 4 && gl_minor >= 3) {
        glsl_version = "#version 430";
    }

    ImGui_ImplOpenGL3_Init(glsl_version);

    // Apply initial DPI and global base font size BEFORE loading fonts.
    dpi_scale_ = queryWindowDpiScale(glfw_window);
    dpi_state_ = std::make_unique<DpiScaleState>();
    const float base_font_size = UI::Typography::getBaseSize();
    ImGuiStyle& style = ImGui::GetStyle();
    style.FontScaleDpi = dpi_scale_;
    style.FontSizeBase = base_font_size;
    style._NextFrameFontSizeBase = base_font_size;

    // Single editor font family: Verdana (Dear ImGui 1.93.1 dynamically rasterizes
    // all needed BMP glyphs including Latin & Polish/Central European on demand
    // at any Small/Body/Title size and DPI scale).
    ImFont* primary_font = nullptr;
    const auto verdana_path = findVerdanaFontPath();
    if (!verdana_path.empty()) {
        ImFontConfig verdana_cfg{};
        verdana_cfg.SizePixels = kReferenceFontSize;
        verdana_cfg.Flags |= ImFontFlags_NoLoadError;
        const std::string utf8_path = pathToUtf8(verdana_path);
        primary_font = io.Fonts->AddFontFromFileTTF(utf8_path.c_str(),
                                                    kReferenceFontSize,
                                                    &verdana_cfg);
        if (primary_font) {
            spdlog::info("Loaded primary UI font: Verdana ({})", utf8_path);
        } else {
            spdlog::warn(
                "Found Verdana at '{}' but failed to load; falling back to ImGui default font.",
                utf8_path);
        }
    }

    if (!primary_font) {
        if (verdana_path.empty()) {
            spdlog::warn(
                "Verdana font (verdana.ttf) not found; falling back to ImGui default font.");
        }
        ImFontConfig fallback_cfg{};
        fallback_cfg.SizePixels = kReferenceFontSize;
        primary_font = io.Fonts->AddFontDefaultVector(&fallback_cfg);
        if (!primary_font) {
            primary_font = io.Fonts->AddFontDefault(&fallback_cfg);
        }
    }
    io.FontDefault = primary_font;

    // Merge FontAwesome 6 icons into the SAME primary font so icons dynamically
    // scale with Small/Body/Title roles and monitor DPI.
    const auto fa_path = findBundledFontPath("fa-solid-900.ttf");
    if (!fa_path.empty()) {
        ImFontConfig icon_cfg{};
        icon_cfg.MergeMode = true;
        icon_cfg.PixelSnapH = true;
        icon_cfg.SizePixels = kReferenceFontSize;
        icon_cfg.GlyphMinAdvanceX = kReferenceFontSize;
        icon_cfg.Flags |= ImFontFlags_NoLoadError;
        static const ImWchar icon_ranges[] = { 0xe005, 0xf8ff, 0 }; // FontAwesome 6 range
        static const ImWchar icon_exclude_ranges[] = { 0x0001, 0xe004, 0xf900, 0xffff, 0 };
        icon_cfg.GlyphExcludeRanges = icon_exclude_ranges;
        const std::string utf8_fa = pathToUtf8(fa_path);
        if (!io.Fonts->AddFontFromFileTTF(utf8_fa.c_str(), kReferenceFontSize,
                                          &icon_cfg, icon_ranges)) {
            spdlog::warn("Failed to merge FontAwesome icons from '{}'", utf8_fa);
        }
    } else {
        spdlog::warn("FontAwesome icon font (fa-solid-900.ttf) not found.");
    }

    // Load crisp pixel-snapped Verdana Bold (same Verdana font family) for
    // Tibia / OTClient-style map HUD overlays (creature names, spawn timers,
    // In-Game Preview nameplate). Falls back cleanly to primary font when absent.
    ImFont* bold_font = nullptr;
    const auto verdana_bold_path = findVerdanaBoldFontPath();
    if (!verdana_bold_path.empty()) {
        ImFontConfig bold_cfg{};
        bold_cfg.SizePixels = kReferenceFontSize;
        bold_cfg.PixelSnapH = true;
        bold_cfg.OversampleH = 1;
        bold_cfg.OversampleV = 1;
        bold_cfg.ExtraSizeScale = kBoldHudExtraSizeScale;
        bold_cfg.RasterizerMultiply = kBoldHudRasterizerMultiply;
        bold_cfg.Flags |= ImFontFlags_NoLoadError;
        const std::string utf8_bold_path = pathToUtf8(verdana_bold_path);
        bold_font = io.Fonts->AddFontFromFileTTF(utf8_bold_path.c_str(),
                                                 kReferenceFontSize,
                                                 &bold_cfg);
        if (bold_font) {
            spdlog::info("Loaded bold Verdana font: {}", utf8_bold_path);
        } else {
            spdlog::warn(
                "Found Verdana Bold at '{}' but failed to load; falling back to primary Verdana.",
                utf8_bold_path);
        }
    } else {
        spdlog::debug(
            "Verdana Bold (verdanab.ttf) not found; HUD overlays will fall back to primary Verdana.");
    }
    UI::Typography::setBoldFont(bold_font);

    spdlog::info("ImGui initialized with {} (DPI scale: {:.2f}x, base font: {:.0f} pt)",
                 glsl_version, dpi_scale_, base_font_size);
    initialized_ = true;
    return true;
}

void ImGuiBackend::shutdown() {
    if (!initialized_) {
        return;
    }

    UI::Typography::setBoldFont(nullptr);
    if (crosshair_cursor_) {
        if (native_window_ && crosshair_override_active_) {
            glfwSetCursor(static_cast<GLFWwindow*>(native_window_), nullptr);
        }
        glfwDestroyCursor(crosshair_cursor_);
        crosshair_cursor_ = nullptr;
    }
    crosshair_override_active_ = false;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    dpi_state_.reset();
    native_window_ = nullptr;
    dpi_scale_ = 1.0f;
    initialized_ = false;
}

void ImGuiBackend::newFrame() {
    syncDpiScale();
    syncBaseFontSize();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void ImGuiBackend::renderDrawData() {
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

void ImGuiBackend::setCrosshairCursorOverride(bool active) {
    if (!initialized_ || !native_window_) {
        return;
    }
    auto* glfw_window = static_cast<GLFWwindow*>(native_window_);
    ImGuiIO& io = ImGui::GetIO();
    if (active && crosshair_cursor_) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        if (!crosshair_override_active_) {
            glfwSetInputMode(glfw_window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            glfwSetCursor(glfw_window, crosshair_cursor_);
            crosshair_override_active_ = true;
        }
    } else if (crosshair_override_active_) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        glfwSetCursor(glfw_window, nullptr);
        crosshair_override_active_ = false;
    }
}

void ImGuiBackend::syncDpiScale() {
    if (!initialized_ || !dpi_state_) {
        return;
    }

    auto* glfw_window = static_cast<GLFWwindow*>(native_window_);
    const float current_scale = queryWindowDpiScale(glfw_window);
    ImGuiStyle& style = ImGui::GetStyle();

    if (!dpi_state_->style_scaled_once) {
        // First frame after initialization (and after Application's initial
        // ApplyTheme call): snapshot clean unscaled 1.0x theme metrics once.
        dpi_state_->base_style = style;
        dpi_state_->base_style._MainScale = 1.0f;
        dpi_scale_ = current_scale;
        applyDpiScale(dpi_scale_);
        dpi_state_->style_scaled_once = true;
        return;
    }

    const bool style_edited = captureExternalStyleEdits(
        style, dpi_state_->last_scaled_style, dpi_state_->base_style);
    const bool scale_changed = std::abs(current_scale - dpi_scale_) > kScaleEpsilon;
    const bool font_scale_drifted = std::abs(style.FontScaleDpi - current_scale) > kScaleEpsilon;

    if (style_edited || scale_changed || font_scale_drifted) {
        dpi_scale_ = current_scale;
        applyDpiScale(dpi_scale_);
        if (scale_changed) {
            spdlog::info("ImGui DPI scale updated to {:.2f}x", dpi_scale_);
        }
    }
}

void ImGuiBackend::syncBaseFontSize() {
    if (!initialized_) {
        return;
    }
    ImGuiStyle& style = ImGui::GetStyle();
    const float target_size = UI::Typography::getBaseSize();
    if (std::abs(style.FontSizeBase - target_size) > kScaleEpsilon) {
        style.FontSizeBase = target_size;
        style._NextFrameFontSizeBase = target_size;
    }
}

void ImGuiBackend::applyDpiScale(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    restoreUnscaledMetrics(style, dpi_state_->base_style);
    if (std::abs(scale - 1.0f) > kScaleEpsilon) {
        style.ScaleAllSizes(scale);
    }
    style.FontScaleDpi = scale;
    dpi_state_->last_scaled_style = style;
}

} // namespace Platform
} // namespace MapEditor
