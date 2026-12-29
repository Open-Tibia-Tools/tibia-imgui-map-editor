#include "Platform/ImGuiBackend.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "Utils/PathUtf8.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>
#include <imgui_internal.h>
#include <misc/freetype/imgui_freetype.h>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>
#include <vector>

#if !defined(IMGUI_VERSION_NUM) || IMGUI_VERSION_NUM < 19200
#  error "ImGuiBackend DPI scaling requires Dear ImGui 1.92.0 or newer."
#endif

namespace MapEditor::Platform {

namespace {

constexpr float kMinDpiScale = 0.75f;
constexpr float kMaxDpiScale = 4.0f;
constexpr float kScaleEpsilon = 1e-3f;
constexpr float kReferenceFontSize = UI::Typography::DEFAULT_BASE_SIZE;
// Matches Tibia / OTClientV8 verdana-11px-rounded & REDUX-WX 11px EM Verdana Bold:
// verdanab.ttf has (ascent - descent) / unitsPerEm = 2489 / 2048 = 1.21533, so
// 11.1px EM == 13.5px in ImGui's ScaleForPixelHeight (Role::Small 13px * 1.0385).
constexpr float kBoldHudExtraSizeScale = 13.5f / 13.0f;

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

[[nodiscard]] float computeUiScale(const IWindow* window) {
    if (!window) {
        return 1.0f;
    }
    const float display_scale = window->getDisplayScale();
    const float pixel_density = window->getPixelDensity();
    float raw_scale = 1.0f;
    if (display_scale > 0.0f && pixel_density > 0.0f &&
        std::isfinite(display_scale) && std::isfinite(pixel_density)) {
        raw_scale = display_scale / pixel_density;
    }
    return std::clamp(raw_scale, kMinDpiScale, kMaxDpiScale);
}

} // namespace

ImGuiBackend::ImGuiBackend() = default;

ImGuiBackend::~ImGuiBackend() {
    shutdown();
}

bool ImGuiBackend::initialize(IWindow& window, Rendering::GpuDevice& gpu_device,
                              const char* ini_path) {
    if (initialized_) {
        return true;
    }
    if (!gpu_device.isValid()) {
        spdlog::error("Cannot initialize ImGuiBackend without a valid GpuDevice.");
        return false;
    }

    auto* sdl_window = static_cast<SDL_Window*>(window.getNativeHandle());
    if (!sdl_window) {
        spdlog::error("Cannot initialize ImGuiBackend without a valid SDL_Window.");
        return false;
    }

    window_ = &window;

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
    io.ConfigNavCaptureKeyboard = false;

    // Single-owner host-managed DPI policy: ImGuiBackend exclusively owns
    // style.FontScaleDpi and style.ScaleAllSizes() from SDL3 display metrics.
    io.ConfigDpiScaleFonts = false;
    io.ConfigDpiScaleViewports = false;

    if (ini_path && ini_path[0] != '\0') {
        io.IniFilename = ini_path;
    }

    ImGui::StyleColorsDark();

    if (!ImGui_ImplSDL3_InitForSDLGPU(sdl_window)) {
        spdlog::error("Failed to initialize ImGui SDL3 GPU backend.");
        ImGui::DestroyContext();
        window_ = nullptr;
        return false;
    }

    crosshair_cursor_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);

    const SDL_GPUTextureFormat swapchain_format =
        SDL_GetGPUSwapchainTextureFormat(gpu_device.handle(), sdl_window);
    if (swapchain_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
        spdlog::error("Failed to query SDL_GPU swapchain format: {}",
                      SDL_GetError());
        if (crosshair_cursor_) {
            SDL_DestroyCursor(crosshair_cursor_);
            crosshair_cursor_ = nullptr;
        }
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        window_ = nullptr;
        return false;
    }

    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device = gpu_device.handle();
    init_info.ColorTargetFormat = swapchain_format;
    init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    init_info.SwapchainComposition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    init_info.PresentMode = SDL_GPU_PRESENTMODE_VSYNC;

    if (!ImGui_ImplSDLGPU3_Init(&init_info)) {
        spdlog::error("Failed to initialize ImGui SDL_GPU3 backend.");
        if (crosshair_cursor_) {
            SDL_DestroyCursor(crosshair_cursor_);
            crosshair_cursor_ = nullptr;
        }
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        window_ = nullptr;
        return false;
    }

    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
    UI::SetSamplerCallbacks(UI::SamplerCallbacks{
        .set_nearest = platform_io.DrawCallback_SetSamplerNearest,
        .set_linear = platform_io.DrawCallback_SetSamplerLinear,
        .reset_render_state = platform_io.DrawCallback_ResetRenderState,
    });

    // FreeType light hinting matches ClearType-style vertical snapping while
    // preserving horizontal glyph spacing across DPI scales.
    io.Fonts->FontLoaderFlags |= ImGuiFreeTypeLoaderFlags_LightHinting;

    dpi_scale_ = computeUiScale(window_);
    const float base_font_size = UI::Typography::getBaseSize();
    ImGuiStyle& style = ImGui::GetStyle();
    style.FontScaleDpi = dpi_scale_;
    style.FontSizeBase = base_font_size;
    style._NextFrameFontSizeBase = base_font_size;

    ImFont* primary_font = nullptr;
    const auto verdana_path = findVerdanaFontPath();
    if (!verdana_path.empty()) {
        ImFontConfig verdana_cfg{};
        verdana_cfg.SizePixels = kReferenceFontSize;
        verdana_cfg.Flags |= ImFontFlags_NoLoadError;
        const std::string utf8_path = Utils::fromUtf8Path(verdana_path);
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

    const auto fa_path = findBundledFontPath("fa-solid-900.ttf");
    if (!fa_path.empty()) {
        ImFontConfig icon_cfg{};
        icon_cfg.MergeMode = true;
        icon_cfg.PixelSnapH = true;
        icon_cfg.SizePixels = kReferenceFontSize;
        icon_cfg.GlyphMinAdvanceX = kReferenceFontSize;
        icon_cfg.Flags |= ImFontFlags_NoLoadError;
        static const ImWchar icon_ranges[] = { 0xe005, 0xf8ff, 0 };
        static const ImWchar icon_exclude_ranges[] = { 0x0001, 0xe004, 0xf900, 0xffff, 0 };
        icon_cfg.GlyphExcludeRanges = icon_exclude_ranges;
        const std::string utf8_fa = Utils::fromUtf8Path(fa_path);
        if (!io.Fonts->AddFontFromFileTTF(utf8_fa.c_str(), kReferenceFontSize,
                                          &icon_cfg, icon_ranges)) {
            spdlog::warn("Failed to merge FontAwesome icons from '{}'", utf8_fa);
        }
    } else {
        spdlog::warn("FontAwesome icon font (fa-solid-900.ttf) not found.");
    }

    ImFont* bold_font = nullptr;
    const auto verdana_bold_path = findVerdanaBoldFontPath();
    if (!verdana_bold_path.empty()) {
        ImFontConfig bold_cfg{};
        bold_cfg.SizePixels = kReferenceFontSize;
        bold_cfg.PixelSnapH = true;
        bold_cfg.OversampleH = 1;
        bold_cfg.OversampleV = 1;
        bold_cfg.ExtraSizeScale = kBoldHudExtraSizeScale;
        bold_cfg.Flags |= ImFontFlags_NoLoadError;
        const std::string utf8_bold_path = Utils::fromUtf8Path(verdana_bold_path);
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

    spdlog::info("ImGui initialized with SDL3 + SDL_GPU3 ({}) + FreeType (UI scale: {:.2f}x, base font: {:.0f} pt)",
                 gpu_device.getDriverName(), dpi_scale_, base_font_size);
    initialized_ = true;
    return true;
}

void ImGuiBackend::shutdown() {
    if (!initialized_) {
        return;
    }

    UI::SetSamplerCallbacks({});
    UI::Typography::setBoldFont(nullptr);
    if (crosshair_cursor_) {
        if (crosshair_override_active_) {
            if (SDL_Cursor* def = SDL_GetDefaultCursor()) {
                SDL_SetCursor(def);
            }
        }
        SDL_DestroyCursor(crosshair_cursor_);
        crosshair_cursor_ = nullptr;
    }
    crosshair_override_active_ = false;

    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    window_ = nullptr;
    dpi_scale_ = 1.0f;
    style_initialized_ = false;
    applied_theme_epoch_ = 0;
    initialized_ = false;
}

void ImGuiBackend::newFrame() {
    syncDpiScale();
    syncBaseFontSize();
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void ImGuiBackend::prepareDrawData(Rendering::GpuFrameContext& frame_ctx) {
    SDL_GPUCommandBuffer* cmd = frame_ctx.commandBuffer();
    if (!initialized_ || !cmd) {
        return;
    }
    if (ImDrawData* draw_data = ImGui::GetDrawData()) {
        ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, cmd);
    }
}

void ImGuiBackend::renderDrawData(Rendering::GpuFrameContext& frame_ctx) {
    SDL_GPUCommandBuffer* cmd = frame_ctx.commandBuffer();
    SDL_GPURenderPass* render_pass = frame_ctx.activeSwapchainRenderPass();
    if (!initialized_ || !cmd || !render_pass) {
        return;
    }
    if (ImDrawData* draw_data = ImGui::GetDrawData()) {
        ImGui_ImplSDLGPU3_RenderDrawData(draw_data, cmd, render_pass);
    }
}

void ImGuiBackend::renderPlatformWindows() {
    if (!initialized_) {
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
}

void ImGuiBackend::setTheme(ThemeType theme) {
    if (theme_ != theme) {
        theme_ = theme;
        ++theme_epoch_;
    }
}

void ImGuiBackend::setCrosshairCursorOverride(bool active) {
    if (!initialized_ || !window_) {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (active && crosshair_cursor_) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        if (!crosshair_override_active_) {
            SDL_SetCursor(crosshair_cursor_);
            crosshair_override_active_ = true;
        }
    } else if (crosshair_override_active_) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        if (SDL_Cursor* def = SDL_GetDefaultCursor()) {
            SDL_SetCursor(def);
        }
        crosshair_override_active_ = false;
    }
}

void ImGuiBackend::syncDpiScale() {
    if (!initialized_) {
        return;
    }

    const float ui_scale = computeUiScale(window_);
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool scale_changed = std::abs(ui_scale - dpi_scale_) > kScaleEpsilon;
    const bool theme_changed = (theme_epoch_ != applied_theme_epoch_);
    const bool font_scale_drifted = std::abs(style.FontScaleDpi - ui_scale) > kScaleEpsilon;

    if (!style_initialized_ || theme_changed || scale_changed || font_scale_drifted) {
        dpi_scale_ = ui_scale;
        applyStyleAndScale(ui_scale);
        style_initialized_ = true;
        applied_theme_epoch_ = theme_epoch_;
        if (scale_changed) {
            spdlog::info("ImGui UI scale updated to {:.2f}x", dpi_scale_);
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

void ImGuiBackend::applyStyleAndScale(float ui_scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle{};
    ApplyTheme(theme_);
    if (std::abs(ui_scale - 1.0f) > kScaleEpsilon) {
        style.ScaleAllSizes(ui_scale);
    }
    const float base_font_size = UI::Typography::getBaseSize();
    style.FontScaleDpi = ui_scale;
    style.FontSizeBase = base_font_size;
    style._NextFrameFontSizeBase = base_font_size;
}

} // namespace MapEditor::Platform
