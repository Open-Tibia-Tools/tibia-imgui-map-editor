#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>
#include <imgui_internal.h>
#include <stb_image_write.h>
#include <IconsFontAwesome6.h>

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "IO/Otbm/OtbmReader.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Ribbon/Panels/BrushesPanel.h"
#include "UI/Ribbon/Panels/EditPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/Panels/PalettesPanel.h"
#include "UI/Ribbon/Panels/SelectionPanel.h"
#include "UI/Ribbon/Panels/ThemePanel.h"
#include "UI/Ribbon/Panels/ViewPanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_4.h>
#endif

namespace VisualProof {

namespace fs = std::filesystem;
using namespace MapEditor;

constexpr int kCaptureWidth = 1920;
constexpr int kCaptureHeight = 1080;

inline std::string normalizeGpuDriverArg(std::string_view arg) {
  if (arg.empty() || arg == "auto") return {};
  if (arg == "d3d12" || arg == "direct3d12") return "direct3d12";
  if (arg == "vulkan") return "vulkan";
  return std::string(arg);
}

inline fs::path findDataRoot() {
  std::error_code ec;
  const auto bundled = Services::StoragePaths::getBundledDataDir();
  if (fs::is_directory(bundled / "1098", ec)) return bundled;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &cand : {cwd / "data", exe / ".." / ".." / "data",
                           exe / ".." / "data", cwd / ".." / "data"}) {
    ec.clear();
    if (fs::is_directory(cand / "1098", ec)) return cand.lexically_normal();
  }
  return bundled;
}

inline fs::path findAssetsPngDir() {
  std::error_code ec;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &cand : {cwd / "assets" / "png", exe / "assets" / "png",
                           exe / ".." / "assets" / "png", exe / ".." / ".." / "assets" / "png"}) {
    ec.clear();
    if (fs::is_directory(cand, ec)) return cand.lexically_normal();
  }
  return fs::path("assets/png");
}

inline fs::path findFontFile(const char *name) {
  std::error_code ec;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  const auto data_root = findDataRoot();
  for (const auto &cand : {data_root / "fonts" / name, cwd / "data" / "fonts" / name,
                           cwd / "ImguiMapEditor" / "ext" / "fontawesome6" / name,
                           exe / ".." / ".." / "ImguiMapEditor" / "ext" / "fontawesome6" / name}) {
    ec.clear();
    if (fs::is_regular_file(cand, ec)) return cand.lexically_normal();
  }
#ifdef _WIN32
  const fs::path win_font = fs::path("C:/Windows/Fonts") / name;
  ec.clear();
  if (fs::is_regular_file(win_font, ec)) return win_font;
#endif
  return {};
}

inline std::string queryDxgiAdapterName() {
#ifdef _WIN32
  IDXGIFactory4 *factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) return {};
  SIZE_T best_vram = 0;
  std::string best_name;
  IDXGIAdapter1 *raw = nullptr;
  for (UINT i = 0; factory->EnumAdapters1(i, &raw) != DXGI_ERROR_NOT_FOUND; ++i) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(raw->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
        (best_name.empty() || desc.DedicatedVideoMemory > best_vram)) {
      best_vram = desc.DedicatedVideoMemory;
      const int n = WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nullptr, 0, nullptr, nullptr);
      if (n > 1) {
        best_name.assign(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, best_name.data(), n, nullptr, nullptr);
      }
    }
    raw->Release();
    raw = nullptr;
  }
  factory->Release();
  return best_name;
#else
  return {};
#endif
}

struct GpuOffscreenContext {
  Rendering::GpuDevice device;
  Rendering::GpuPipelineCache pipelines;
  Rendering::GpuStagingRing staging;
  std::string driver_name, dxgi_adapter, requested_driver_;
  SDL_Window *window_ = nullptr;
  bool video_initialized_ = false, debug_mode_ = false, log_hook_installed_ = false;
  fs::path shader_dir_;
  SDL_LogOutputFunction prev_log_fn_ = nullptr;
  void *prev_log_userdata_ = nullptr;
  SDL_LogPriority prev_gpu_priority_ = SDL_LOG_PRIORITY_INFO;
  mutable std::mutex log_mutex_;
  std::vector<std::string> validation_messages_;

  GpuOffscreenContext(bool debug_gpu, std::string requested_driver, fs::path shader_dir)
      : requested_driver_(std::move(requested_driver)), debug_mode_(debug_gpu),
        shader_dir_(std::move(shader_dir)) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      throw std::runtime_error(std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError());
    video_initialized_ = true;
    SDL_GetLogOutputFunction(&prev_log_fn_, &prev_log_userdata_);
    prev_gpu_priority_ = SDL_GetLogPriority(SDL_LOG_CATEGORY_GPU);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
    SDL_SetLogOutputFunction(&GpuOffscreenContext::logHook, this);
    log_hook_installed_ = true;
    window_ = SDL_CreateWindow("VisualProofCapture", kCaptureWidth, kCaptureHeight, SDL_WINDOW_HIDDEN);
    if (!window_) { shutdown(); throw std::runtime_error(std::string("SDL_CreateWindow failed: ") + SDL_GetError()); }
    initializeDevice();
  }
  ~GpuOffscreenContext() { shutdown(); }
  GpuOffscreenContext(const GpuOffscreenContext &) = delete;
  GpuOffscreenContext &operator=(const GpuOffscreenContext &) = delete;

  void initializeDevice() {
    if (device.isValid()) return;
    const Rendering::GpuDevice::Options opts{
        .debug_mode = debug_mode_, .driver_name = requested_driver_, .prefer_low_power = false};
    if (!device.initialize(opts))
      throw std::runtime_error(std::string("GpuDevice::initialize failed: ") + SDL_GetError());
    if (!pipelines.initialize(device.handle(), shader_dir_)) {
      device.shutdown(); throw std::runtime_error("GpuPipelineCache::initialize failed");
    }
    if (!staging.initialize(device.handle())) {
      pipelines.shutdown(); device.shutdown(); throw std::runtime_error("GpuStagingRing::initialize failed");
    }
    driver_name = std::string(device.getDriverName());
    dxgi_adapter = queryDxgiAdapterName();
  }

  void shutdownDevice() noexcept {
    if (device.isValid()) (void)device.waitForIdle();
    staging.shutdown(); pipelines.shutdown(); device.shutdown();
  }

  void shutdown() noexcept {
    shutdownDevice();
    if (window_) { SDL_DestroyWindow(window_); window_ = nullptr; }
    if (log_hook_installed_) {
      SDL_SetLogOutputFunction(prev_log_fn_, prev_log_userdata_);
      SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_gpu_priority_);
      log_hook_installed_ = false;
    }
    if (video_initialized_) { SDL_QuitSubSystem(SDL_INIT_VIDEO); video_initialized_ = false; }
  }

  [[nodiscard]] SDL_Window *window() const noexcept { return window_; }

  void submitAndWait(SDL_GPUCommandBuffer *cmd) const {
    if (!cmd) throw std::runtime_error("submitAndWait called with null command buffer");
    Rendering::GpuFence fence(device.handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    if (!fence)
      throw std::runtime_error(std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError());
    SDL_GPUFence *raw = fence.get();
    if (!SDL_WaitForGPUFences(device.handle(), true, &raw, 1u))
      throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError());
  }

  void renderMapFrameAndWait(Rendering::MapRenderer &renderer, const Domain::ChunkedMap &map,
                             Rendering::RenderState &state, int vw, int vh,
                             const Rendering::AnimationTicks &ticks) {
    staging.reset();
    if (!staging.mapBatch(true)) throw std::runtime_error("GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (!cmd) { staging.unmapAll(); throw std::runtime_error(std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError()); }
    Rendering::GpuFrameContext frame_ctx;
    frame_ctx.beginFrame(device.handle(), cmd, &staging);
    renderer.render(frame_ctx, map, state, vw, vh, ticks);
    frame_ctx.endFrame();
    staging.unmapAll();
    submitAndWait(cmd);
  }

  std::vector<uint8_t> readTextureTopDown(SDL_GPUTexture *tex, int w, int h) {
    std::vector<uint8_t> rgba;
    if (!Rendering::GpuReadback::downloadTextureRgba(
            device, tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h), rgba))
      throw std::runtime_error("GpuReadback::downloadTextureRgba failed");
    return rgba;
  }

  void assertNoValidationErrors() const {
    std::lock_guard<std::mutex> lock(log_mutex_);
    if (validation_messages_.empty()) return;
    std::string joined = "SDL_GPU validation errors (" + std::to_string(validation_messages_.size()) + "):\n";
    for (const auto &msg : validation_messages_) joined += "  " + msg + "\n";
    throw std::runtime_error(joined);
  }

private:
  static void SDLCALL logHook(void *userdata, int category, SDL_LogPriority priority, const char *msg) {
    if (auto *self = static_cast<GpuOffscreenContext *>(userdata)) self->onLog(category, priority, msg);
  }
  void onLog(int category, SDL_LogPriority priority, const char *msg) noexcept {
    if (prev_log_fn_) prev_log_fn_(prev_log_userdata_, category, priority, msg);
    if (category != SDL_LOG_CATEGORY_GPU || !msg) return;
    const std::string_view sv(msg);
    bool issue = (priority >= SDL_LOG_PRIORITY_ERROR);
    if (!issue && priority == SDL_LOG_PRIORITY_WARN && sv.find("WinPixEventRuntime.dll") == std::string_view::npos) {
      issue = sv.find("validation") != std::string_view::npos || sv.find("Validation") != std::string_view::npos ||
              sv.find("D3D12") != std::string_view::npos || sv.find("VUID-") != std::string_view::npos ||
              sv.find("ERROR") != std::string_view::npos || sv.find("WARNING") != std::string_view::npos ||
              sv.find("SDL_GPU") != std::string_view::npos || sv.find("GPU") != std::string_view::npos;
    }
    if (!issue) return;
    try { std::lock_guard<std::mutex> lock(log_mutex_); validation_messages_.push_back(msg); } catch (...) {}
  }
};

inline void saveTopDownPng(const fs::path &path, const std::vector<uint8_t> &top_down_rgba, int w, int h) {
  const std::string utf8 = Utils::fromUtf8Path(path);
  if (!stbi_write_png(utf8.c_str(), w, h, 4, top_down_rgba.data(), w * 4)) {
    throw std::runtime_error("stbi_write_png failed: " + utf8);
  }
}

inline std::pair<size_t, int> compareRgbaPixels(const std::vector<uint8_t> &a,
                                                const std::vector<uint8_t> &b) {
  size_t diff = 0;
  int max_delta = 0;
  const size_t n = std::min(a.size(), b.size()) / 4u;
  for (size_t i = 0; i < n; ++i) {
    const int md = std::max({std::abs(int(a[i * 4 + 0]) - int(b[i * 4 + 0])),
                             std::abs(int(a[i * 4 + 1]) - int(b[i * 4 + 1])),
                             std::abs(int(a[i * 4 + 2]) - int(b[i * 4 + 2])),
                             std::abs(int(a[i * 4 + 3]) - int(b[i * 4 + 3]))});
    if (md > 0) { ++diff; max_delta = std::max(max_delta, md); }
  }
  return {diff, max_delta};
}

struct ScopedImGuiSdl {
  UI::ImGuiContextData ctx_data{};
  ImGuiStyle base_style{};

  ScopedImGuiSdl(SDL_Window *win, Rendering::GpuDevice &device) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    (void)UI::attachImGuiContextData(&ctx_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigDpiScaleFonts = false;
    io.ConfigDpiScaleViewports = false;

    if (!ImGui_ImplSDL3_InitForSDLGPU(win)) {
      throw std::runtime_error("ImGui_ImplSDL3_InitForSDLGPU failed");
    }
    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device = device.handle();
    init_info.ColorTargetFormat = Rendering::GpuRenderTarget::FORMAT;
    init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (!ImGui_ImplSDLGPU3_Init(&init_info)) {
      ImGui_ImplSDL3_Shutdown();
      throw std::runtime_error("ImGui_ImplSDLGPU3_Init failed");
    }
    ImGuiPlatformIO &platform_io = ImGui::GetPlatformIO();
    UI::SetSamplerCallbacks(UI::SamplerCallbacks{
        .set_nearest = platform_io.DrawCallback_SetSamplerNearest,
        .set_linear = platform_io.DrawCallback_SetSamplerLinear,
        .reset_render_state = platform_io.DrawCallback_ResetRenderState,
    });

    constexpr float kBase = UI::Typography::DEFAULT_BASE_SIZE;
    UI::Typography::setBaseSize(kBase);
    const fs::path verdana = findFontFile("verdana.ttf");
    ImFont *primary = nullptr;
    if (!verdana.empty()) {
      ImFontConfig cfg{};
      cfg.SizePixels = kBase;
      primary = io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(verdana).c_str(), kBase, &cfg);
    }
    if (!primary) {
      ImFontConfig cfg{};
      cfg.SizePixels = kBase;
      primary = io.Fonts->AddFontDefaultVector(&cfg);
    }
    io.FontDefault = primary;

    const fs::path fa = findFontFile("fa-solid-900.ttf");
    if (!fa.empty()) {
      ImFontConfig icfg{};
      icfg.MergeMode = true;
      icfg.PixelSnapH = true;
      icfg.SizePixels = kBase;
      icfg.GlyphMinAdvanceX = kBase;
      static const ImWchar icon_ranges[] = {0xe005, 0xf8ff, 0};
      static const ImWchar icon_excl[] = {0x0001, 0xe004, 0xf900, 0xffff, 0};
      icfg.GlyphExcludeRanges = icon_excl;
      (void)io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(fa).c_str(), kBase, &icfg, icon_ranges);
    }

    const fs::path verdanab = findFontFile("verdanab.ttf");
    if (!verdanab.empty()) {
      ImFontConfig bcfg{};
      bcfg.SizePixels = kBase;
      bcfg.PixelSnapH = true;
      bcfg.OversampleH = 1;
      bcfg.OversampleV = 1;
      bcfg.ExtraSizeScale = 13.5f / 13.0f;
      bcfg.RasterizerMultiply = 1.40f;
      UI::Typography::setBoldFont(
          io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(verdanab).c_str(), kBase, &bcfg));
    }

    ApplyTheme(ThemeType::DocumentDark);
    base_style = ImGui::GetStyle();
    base_style._MainScale = 1.0f;
  }

  ~ScopedImGuiSdl() {
    UI::SetSamplerCallbacks({});
    UI::Typography::setBoldFont(nullptr);
    (void)UI::detachImGuiContextData(&ctx_data);
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
  }

  void applyDpiScale(float scale) const {
    ImGuiStyle &style = ImGui::GetStyle();
    style = base_style;
    if (std::abs(scale - 1.0f) > 1e-3f) style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FontSizeBase = UI::Typography::DEFAULT_BASE_SIZE;
    style._NextFrameFontSizeBase = UI::Typography::DEFAULT_BASE_SIZE;
  }

  void beginFrame(Rendering::GpuDevice &device, Rendering::GpuStagingRing &staging,
                  Rendering::GpuFrameContext &frame_ctx) const {
    staging.reset();
    if (!staging.mapBatch(true)) throw std::runtime_error("ScopedImGuiSdl: mapBatch failed");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (!cmd) {
      staging.unmapAll();
      throw std::runtime_error(std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
    }
    frame_ctx.beginFrame(device.handle(), cmd, &staging);
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImGui::NewFrame();
  }

  std::vector<uint8_t> endAndReadTopDown(Rendering::GpuDevice &device,
                                         Rendering::GpuStagingRing &staging,
                                         Rendering::GpuFrameContext &frame_ctx,
                                         Rendering::GpuRenderTarget &target) const {
    ImGui::Render();
    SDL_GPUCommandBuffer *cmd = frame_ctx.commandBuffer();
    frame_ctx.setSwapchainTarget(target.texture(), static_cast<uint32_t>(target.getWidth()),
                                 static_cast<uint32_t>(target.getHeight()), target.format());
    if (!frame_ctx.flushPendingOverlayUploads()) {
      throw std::runtime_error("flushPendingOverlayUploads failed");
    }
    ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd);
    const SDL_GPUColorTargetInfo ct =
        target.makeClearColorTargetInfo(0.08f, 0.08f, 0.09f, 1.0f, true);
    SDL_GPURenderPass *pass = frame_ctx.beginSwapchainRenderPass(ct, nullptr);
    if (!pass) throw std::runtime_error("beginSwapchainRenderPass failed");
    ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd, pass);
    frame_ctx.endSwapchainRenderPass();
    staging.unmapAll();
    Rendering::GpuFence fence(device.handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    if (!fence) {
      throw std::runtime_error(
          std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError());
    }
    SDL_GPUFence *raw = fence.get();
    if (!SDL_WaitForGPUFences(device.handle(), true, &raw, 1u)) {
      throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError());
    }
    frame_ctx.endFrame();
    staging.reset();

    std::vector<uint8_t> rgba;
    if (!Rendering::GpuReadback::downloadTextureRgba(
            device, target.texture(), static_cast<uint32_t>(target.getWidth()),
            static_cast<uint32_t>(target.getHeight()), rgba)) {
      throw std::runtime_error("GpuReadback::downloadTextureRgba failed for ImGui target");
    }
    return rgba;
  }
};

inline void captureFullUiAtDpiScales(GpuOffscreenContext &gpu, const fs::path &data_1098_dir,
                                     const fs::path &out_dir, const fs::path &shader_dir) {
  const fs::path otbm_path = data_1098_dir / "thais.otbm";
  const fs::path ver_data = findDataRoot() / "1098";

  Domain::ClientVersion cv;
  cv.setVersion(1098); cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setOtbVersion(57); cv.setOtbMajor(3); cv.setClientPath(data_1098_dir);
  cv.setDataDirectory("1098"); cv.setExtended(true);
  cv.setFrameDurations(true); cv.setFrameGroups(true); cv.setTransparent(false);

  Services::ClientDataService client_data;
  auto cd_res = client_data.load(data_1098_dir, data_1098_dir / "items.otb", cv,
                                 Domain::ItemDataSource::OTB, nullptr, true);
  if (!cd_res.success) throw std::runtime_error("1098 client load failed: " + cd_res.error);

  Brushes::BrushSystem brush_system;
  auto &brush_reg = brush_system.getRegistry();
  brush_reg.setClientDataService(&client_data);
  Services::TilesetService tileset_svc(brush_reg);
  tileset_svc.setClientDataService(&client_data);
  if (fs::is_directory(ver_data)) {
    (void)tileset_svc.loadMaterials(ver_data, [&](const IO::MaterialsLoadReport &rep) {
      if (!rep.loaded_items && fs::exists(ver_data / "items.xml")) {
        (void)client_data.loadItemData(ver_data / "items.xml");
      }
    });
    if (client_data.getCreatures().empty() && fs::exists(ver_data / "creatures.xml")) {
      (void)client_data.loadCreatureData(ver_data / "creatures.xml");
    }
  }
  for (const auto &c : client_data.getCreatures()) {
    if (c) (void)brush_reg.upsertCreatureBrush(c->name, c->outfit, c->is_npc);
  }
  (void)tileset_svc.resolveAllPlaceholders();

  auto otbm_res = IO::OtbmReader::read(otbm_path, &client_data.getItemDefinitionStore());
  if (!otbm_res.success || !otbm_res.map) {
    throw std::runtime_error("thais.otbm load failed: " + otbm_res.error);
  }
  Domain::Position center(1000, 1000, 7);
  size_t best_score = 0;
  otbm_res.map->forEachChunk([&](const Domain::Chunk *c, int16_t z) {
    if (z != 7 || !c) return;
    size_t score = 0;
    int32_t sum_x = 0, sum_y = 0, cnt = 0;
    c->forEachTile([&](const Domain::Tile *t) {
      if (t && (t->hasGround() || !t->getItems().empty())) {
        score += 1u + t->getItems().size();
        sum_x += t->getPosition().x;
        sum_y += t->getPosition().y;
        ++cnt;
      }
    });
    if (score > best_score && cnt > 0) {
      best_score = score;
      center = Domain::Position(sum_x / cnt, sum_y / cnt, 7);
    }
  });
  if (best_score == 0 && !otbm_res.map->getTowns().empty()) {
    center = otbm_res.map->getTowns().front().temple_position;
  }

  gpu.shutdownDevice();
  {
    Rendering::RenderingManager rend_mgr;
    rend_mgr.setShaderDirectory(shader_dir);
    Services::TechnicalItemRegistry tech_items;
    rend_mgr.setTechnicalItemRegistry(&tech_items);
    if (!rend_mgr.initializeGpu(nullptr, Rendering::GpuDevice::Options{
            .debug_mode = gpu.debug_mode_,
            .driver_name = gpu.requested_driver_,
            .prefer_low_power = false})) {
      throw std::runtime_error("RenderingManager::initializeGpu failed in UI capture");
    }
    auto *gpu_device = rend_mgr.getGpuDevice();
    auto *pipelines = rend_mgr.getPipelineCache();
    auto *staging = rend_mgr.getStagingRing();
    auto *frame_ctx = rend_mgr.getFrameContext();

    Services::SpriteManager sprite_mgr(client_data.getSpriteSource(), false);
    sprite_mgr.setGpuDevice(gpu_device);
    sprite_mgr.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
    (void)sprite_mgr.getAtlasManager().getWhitePixel();
    (void)sprite_mgr.getInvalidItemPlaceholder();
    sprite_mgr.syncLUTWithAtlas();

    ScopedImGuiSdl imgui(gpu.window(), *gpu_device);
    Services::ViewSettings vs;
    vs.show_minimap_window = true; vs.show_brush_settings = true;
    vs.show_all_floors = true; vs.show_grid = true;
    vs.zoom = 1.0f; vs.current_floor = center.z;
    Domain::SelectionSettings sel_settings;
    Services::AppSettings app_settings;
    Services::HotkeyRegistry hotkey_reg;

    auto map_renderer = rend_mgr.createRenderer(&client_data, &sprite_mgr);
    map_renderer->setViewSettings(&vs);
    rend_mgr.setRenderer(std::move(map_renderer), &sprite_mgr);

    AppLogic::MapTabManager tab_mgr;
    Core::NullNotificationSink null_sink;
    tab_mgr.setClientData(&client_data);
    tab_mgr.setRenderingManager(&rend_mgr);
    const int tab_idx = tab_mgr.openMap(std::move(otbm_res.map), otbm_path);
    auto *session = tab_mgr.getSession(tab_idx);

    auto overlay_mgr = std::make_unique<Presentation::OverlayManager>();
    overlay_mgr->setShaderDirectory(shader_dir);
    UI::MapPanel map_panel(std::move(overlay_mgr));
    map_panel.setViewSettings(vs);
    map_panel.setSelectionSettings(&sel_settings);
    map_panel.setHighlightSettings(&app_settings.highlight);
    map_panel.setBrushController(&brush_system.getController());
    map_panel.setTechnicalItemRegistry(&tech_items);
    map_panel.setEditorSession(session);
    map_panel.setCameraCenter(center);

    UI::MinimapWindow minimap;
    minimap.setShaderDirectory(shader_dir);
    minimap.setViewSettings(&vs);
    minimap.setMap(session->getMap(), &client_data);
    minimap.setNotificationSink(&null_sink);

    UI::IngameBoxWindow ingame_box;
    UI::IconTextureCache icon_cache;
    icon_cache.loadAll(Utils::fromUtf8Path(findAssetsPngDir()), gpu_device);
    UI::Panels::BrushSettingsPanel brush_panel(&brush_system.getSettingsService(),
                                               &brush_system.getController(),
                                               &brush_reg, &icon_cache);

    UI::PaletteWindowManager palette_mgr;
    palette_mgr.initialize(&client_data, &sprite_mgr, &brush_system.getController(),
                           tileset_svc.getTilesetRegistry(),
                           tileset_svc.getPaletteRegistry(), &app_settings, &brush_reg);
    palette_mgr.setMapSession(session->getMap(), &session->getHistoryManager());
    palette_mgr.showOrFocusPalette("Terrain");

    Presentation::MenuBar menu_bar(vs, sel_settings, &map_panel, &tab_mgr);
    menu_bar.setAppSettings(&app_settings);
    menu_bar.setBrushSettingsService(&brush_system.getSettingsService());
    menu_bar.setHotkeyRegistry(&hotkey_reg);
    menu_bar.setPaletteDependencies(&palette_mgr, &tileset_svc.getPaletteRegistry());
    if (const auto mb_toml = Services::StoragePaths::findBundledMenuBarToml(); !mb_toml.empty()) {
      (void)menu_bar.loadBundledMenuBar();
    }

    UI::Ribbon::RibbonController ribbon;
    ribbon.AddPanel(std::make_unique<UI::Ribbon::FilePanel>());
    ribbon.AddPanel(std::make_unique<UI::Ribbon::EditPanel>(&tab_mgr));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::ViewPanel>(vs, &map_panel, &sel_settings));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::ThemePanel>());
    ribbon.AddPanel(std::make_unique<UI::Ribbon::SelectionPanel>(sel_settings, &tab_mgr, &vs));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::BrushesPanel>(&brush_system.getController(), &palette_mgr, &hotkey_reg));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::PalettesPanel>(&palette_mgr, tileset_svc.getPaletteRegistry(), &app_settings));

    Presentation::MainWindow main_win(vs, map_panel, ingame_box, menu_bar, &tab_mgr);
    main_win.setBrushController(&brush_system.getController());
    main_win.setSelectionSettings(&sel_settings);
    main_win.setTechnicalItemRegistry(&tech_items);
    main_win.setBrushRegistry(&brush_reg);

    const Rendering::AnimationTicks ticks = Rendering::AnimationTicks::calculate(5000, 5000);
    Rendering::GpuRenderTarget target(gpu_device->handle());
    target.setClearColorHint(0.08f, 0.08f, 0.09f, 1.0f);
    if (!target.resize(kCaptureWidth, kCaptureHeight))
      throw std::runtime_error("UI capture GpuRenderTarget::resize failed");
    bool dock_built = false;

    auto renderOneUiFrame = [&]() {
      imgui.beginFrame(*gpu_device, *staging, *frame_ctx);
      map_panel.setGpuContext(gpu_device, pipelines, staging, frame_ctx);
      minimap.setGpuContext(gpu_device, pipelines, staging, frame_ctx);
      UI::setActiveSlotStyle(app_settings.slotStyle);
      (void)main_win.renderEditor(session->getMap(), &rend_mgr, &ticks);
      if (!dock_built) {
        dock_built = true;
        ImGuiContext &g = *GImGui;
        ImGuiID dock_id = 0;
        for (int n = 0; n < g.DockContext.Nodes.Data.Size; ++n) {
          auto *node = static_cast<ImGuiDockNode *>(g.DockContext.Nodes.Data[n].val_p);
          if (node && node->IsDockSpace() && node->HostWindow) { dock_id = node->ID; break; }
        }
        if (dock_id != 0) {
          ImGuiID top_id = 0, body_id = 0, left_id = 0, mid_id = 0, right_id = 0, rtop_id = 0, rbot_id = 0;
          ImGui::DockBuilderRemoveNode(dock_id);
          ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_DockSpace);
          ImGui::DockBuilderSetNodeSize(dock_id, ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)));
          ImGui::DockBuilderSplitNode(dock_id, ImGuiDir_Up, 0.09f, &top_id, &body_id);
          ImGui::DockBuilderSplitNode(body_id, ImGuiDir_Left, 0.17f, &left_id, &mid_id);
          ImGui::DockBuilderSplitNode(mid_id, ImGuiDir_Right, 0.22f, &right_id, &mid_id);
          ImGui::DockBuilderSplitNode(right_id, ImGuiDir_Up, 0.45f, &rtop_id, &rbot_id);
          for (const char *w : {"File###RibbonFile", "Edit###RibbonEdit", "View###RibbonView",
                                "Theme###RibbonTheme", "Selection###RibbonSelection",
                                "Brushes###RibbonBrushes", "Palettes"})
            ImGui::DockBuilderDockWindow(w, top_id);
          ImGui::DockBuilderDockWindow("###PaletteWindow_1", left_id);
          ImGui::DockBuilderDockWindow(ICON_FA_MAP " Minimap###MinimapWindow", rtop_id);
          ImGui::DockBuilderDockWindow("Brush settings###BrushSettings", rbot_id);
          const std::string map_win_id = session->getDisplayName() + "###MapSession" + std::to_string(session->getID());
          ImGui::DockBuilderDockWindow(map_win_id.c_str(), mid_id);
          ImGui::DockBuilderFinish(dock_id);
        }
      }
      ribbon.Render();
      const auto cam_p = map_panel.getCameraPosition();
      const auto vp_s = map_panel.getViewportSize();
      minimap.syncWithCamera(cam_p.x, cam_p.y, map_panel.getCurrentFloor(), vp_s.x / 32.0f, vp_s.y / 32.0f);
      minimap.render(&vs.show_minimap_window);
      palette_mgr.renderAllWindows();
      brush_panel.render(&vs.show_brush_settings);
      return imgui.endAndReadTopDown(*gpu_device, *staging, *frame_ctx, target);
    };

    struct DpiTarget { float scale; const char *filename; };
    const DpiTarget targets[] = {{1.0f, "08a_ui_100.png"}, {1.5f, "08b_ui_150.png"}, {2.0f, "08c_ui_200.png"}};
    for (const auto &t : targets) {
      imgui.applyDpiScale(t.scale);
      std::vector<uint8_t> rgba;
      for (int f = 0; f < 8; ++f) {
        rgba = renderOneUiFrame();
        for (int d = 0; d < 40; ++d) {
          const size_t up = sprite_mgr.processAsyncLoads();
          if (sprite_mgr.getPendingLoadCount() == 0 && up == 0) break;
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }
      rgba = renderOneUiFrame();
      saveTopDownPng(out_dir / t.filename, rgba, kCaptureWidth, kCaptureHeight);
      std::cout << "[CAPTURED] " << t.filename << " (DPI=" << t.scale << "x)\n";
    }

    target.reset();
    map_panel.setEditorSession(nullptr);
    map_panel.releaseGpuResources();
    palette_mgr.unbindSession();
    minimap.releaseGpuResources();
    icon_cache.clear();
    (void)tab_mgr.extractAllSessions();
    rend_mgr.release();
    sprite_mgr.shutdownGpu();
  }
  gpu.initializeDevice();
}

} // namespace VisualProof
