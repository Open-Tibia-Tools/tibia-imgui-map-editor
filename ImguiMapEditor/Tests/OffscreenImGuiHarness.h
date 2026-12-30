#pragma once

#include "Tests/GpuOffscreenContext.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>
#include <imgui_internal.h>
#include <misc/freetype/imgui_freetype.h>

#include "Rendering/Core/GpuRenderTarget.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace VisualProof {

inline fs::path findFontFile(const char *name) {
  std::error_code ec;
  const auto exe = Services::StoragePaths{}.getExecutableDir();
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
#elif defined(__APPLE__)
  for (const auto &cand : {fs::path("/System/Library/Fonts/Supplemental") / name,
                           fs::path("/Library/Fonts") / name}) {
    ec.clear();
    if (fs::is_regular_file(cand, ec)) return cand;
  }
#else
  for (const auto &cand : {fs::path("/usr/share/fonts/truetype/msttcorefonts") / name,
                           fs::path("/usr/share/fonts/TTF") / name}) {
    ec.clear();
    if (fs::is_regular_file(cand, ec)) return cand;
  }
#endif
  return {};
}

struct ScopedImGuiSdl {
  UI::ImGuiContextData ctx_data{};
  ImGuiStyle base_style{};
  int capture_width = kCaptureWidth;
  int capture_height = kCaptureHeight;

  ScopedImGuiSdl(SDL_Window *win, Rendering::GpuDevice &device,
                 int width = kCaptureWidth, int height = kCaptureHeight)
      : capture_width(width), capture_height(height) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    (void)UI::attachImGuiContextData(&ctx_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |=
        ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigDpiScaleFonts = false;
    io.ConfigDpiScaleViewports = false;

    if (!ImGui_ImplSDL3_InitForSDLGPU(win)) {
      (void)UI::detachImGuiContextData(&ctx_data);
      ImGui::DestroyContext();
      throw std::runtime_error("ImGui_ImplSDL3_InitForSDLGPU failed");
    }
    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device = device.handle();
    init_info.ColorTargetFormat = Rendering::GpuRenderTarget::FORMAT;
    init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (!ImGui_ImplSDLGPU3_Init(&init_info)) {
      ImGui_ImplSDL3_Shutdown();
      (void)UI::detachImGuiContextData(&ctx_data);
      ImGui::DestroyContext();
      throw std::runtime_error("ImGui_ImplSDLGPU3_Init failed");
    }
    ImGuiPlatformIO &platform_io = ImGui::GetPlatformIO();
    UI::SetSamplerCallbacks(UI::SamplerCallbacks{
        .set_nearest = platform_io.DrawCallback_SetSamplerNearest,
        .reset_render_state = platform_io.DrawCallback_ResetRenderState,
    });

    // FreeType light hinting parity with Platform/ImGuiBackend.cpp.
    io.Fonts->FontLoaderFlags |= ImGuiFreeTypeLoaderFlags_LightHinting;

    constexpr float kBase = UI::Typography::DEFAULT_BASE_SIZE;
    UI::Typography::setBaseSize(kBase);
    const fs::path verdana = findFontFile("verdana.ttf");
    ImFont *primary = nullptr;
    if (!verdana.empty()) {
      ImFontConfig cfg{};
      cfg.SizePixels = kBase;
      cfg.Flags |= ImFontFlags_NoLoadError;
      primary = io.Fonts->AddFontFromFileTTF(
          Utils::fromUtf8Path(verdana).c_str(), kBase, &cfg);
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
      icfg.Flags |= ImFontFlags_NoLoadError;
      static constexpr std::array<ImWchar, 3> kIconRanges{0xe005, 0xf8ff, 0};
      static constexpr std::array<ImWchar, 5> kIconExcl{
          0x0001, 0xe004, 0xf900, 0xffff, 0};
      icfg.GlyphExcludeRanges = kIconExcl.data();
      (void)io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(fa).c_str(), kBase,
                                         &icfg, kIconRanges.data());
    }

    const fs::path verdanab = findFontFile("verdanab.ttf");
    if (!verdanab.empty()) {
      ImFontConfig bcfg{};
      bcfg.SizePixels = kBase;
      bcfg.PixelSnapH = true;
      bcfg.OversampleH = 1;
      bcfg.OversampleV = 1;
      bcfg.ExtraSizeScale = 13.5f / 13.0f;
      bcfg.Flags |= ImFontFlags_NoLoadError;
      UI::Typography::setBoldFont(io.Fonts->AddFontFromFileTTF(
          Utils::fromUtf8Path(verdanab).c_str(), kBase, &bcfg));
    }

    applyTheme(ThemeType::DocumentDark, 1.0f);
  }

  ~ScopedImGuiSdl() {
    UI::SetSamplerCallbacks({});
    UI::Typography::setBoldFont(nullptr);
    (void)UI::detachImGuiContextData(&ctx_data);
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
  }

  ScopedImGuiSdl(const ScopedImGuiSdl &) = delete;
  ScopedImGuiSdl &operator=(const ScopedImGuiSdl &) = delete;

  void applyTheme(ThemeType theme, float dpi_scale = 1.0f) {
    ImGuiStyle &style = ImGui::GetStyle();
    style = ImGuiStyle{};
    ApplyTheme(theme);
    base_style = style;
    base_style._MainScale = 1.0f;
    applyDpiScale(dpi_scale);
  }

  void applyDpiScale(float scale) const {
    ImGuiStyle &style = ImGui::GetStyle();
    style = base_style;
    if (std::abs(scale - 1.0f) > 1e-3f) style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    const float base_size = UI::Typography::getBaseSize();
    style.FontSizeBase = base_size;
    style._NextFrameFontSizeBase = base_size;
  }

  void beginFrame(Rendering::GpuDevice &device, Rendering::GpuStagingRing &staging,
                  Rendering::GpuFrameContext &frame_ctx,
                  const Rendering::GpuRenderTarget &target,
                  float dt_override = 0.0f) const {
    staging.reset();
    if (!staging.mapBatch(true)) {
      throw std::runtime_error("ScopedImGuiSdl: mapBatch failed");
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (!cmd) {
      staging.unmapAll();
      throw std::runtime_error(
          std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
    }
    frame_ctx.beginFrame(device.handle(), cmd, &staging, target.texture(),
                         static_cast<uint32_t>(target.getWidth()),
                         static_cast<uint32_t>(target.getHeight()),
                         target.format());
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(target.getWidth()),
                            static_cast<float>(target.getHeight()));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    if (dt_override > 0.0f) {
      io.DeltaTime = dt_override;
    }
    ImGui::NewFrame();
  }

  std::vector<uint8_t> endAndReadTopDown(Rendering::GpuDevice &device,
                                         Rendering::GpuStagingRing &staging,
                                         Rendering::GpuFrameContext &frame_ctx,
                                         Rendering::GpuRenderTarget &target) const {
    ImGui::Render();
    SDL_GPUCommandBuffer *cmd = frame_ctx.commandBuffer();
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
    Rendering::GpuFence fence(device.handle(),
                              SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    if (!fence) {
      throw std::runtime_error(
          std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") +
          SDL_GetError());
    }
    SDL_GPUFence *raw = fence.get();
    if (!SDL_WaitForGPUFences(device.handle(), true, &raw, 1u)) {
      throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") +
                               SDL_GetError());
    }
    frame_ctx.endFrame();
    staging.reset();

    std::vector<uint8_t> rgba;
    if (!Rendering::GpuReadback::downloadTextureRgba(
            device, target.texture(), static_cast<uint32_t>(target.getWidth()),
            static_cast<uint32_t>(target.getHeight()), rgba)) {
      throw std::runtime_error(
          "GpuReadback::downloadTextureRgba failed for ImGui target");
    }
    return rgba;
  }

  template <typename RenderFn>
  std::vector<uint8_t> runWarmupFrames(Rendering::GpuDevice &device,
                                       Rendering::GpuStagingRing &staging,
                                       Rendering::GpuFrameContext &frame_ctx,
                                       Rendering::GpuRenderTarget &target,
                                       int frame_count,
                                       RenderFn &&render_fn) const {
    const int count = std::max(1, frame_count);
    std::vector<uint8_t> rgba;
    for (int i = 0; i < count; ++i) {
      beginFrame(device, staging, frame_ctx, target);
      render_fn(i);
      rgba = endAndReadTopDown(device, staging, frame_ctx, target);
    }
    return rgba;
  }
};

} // namespace VisualProof
