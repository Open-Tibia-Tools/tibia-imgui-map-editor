#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <stb_image_write.h>

#include "Domain/ChunkedMap.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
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
  const Services::StoragePaths sp;
  const auto bundled = sp.getBundledDataDir();
  if (fs::is_directory(bundled / "1098", ec)) return bundled;
  const auto exe = sp.getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &c : {cwd / "data", exe / ".." / ".." / "data", exe / ".." / "data", cwd / ".." / "data"}) {
    ec.clear();
    if (fs::is_directory(c / "1098", ec)) return c.lexically_normal();
  }
  return bundled;
}

inline fs::path findAssetsPngDir() {
  std::error_code ec;
  const auto exe = Services::StoragePaths{}.getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &c : {cwd / "assets" / "png", exe / "assets" / "png",
                        exe / ".." / "assets" / "png", exe / ".." / ".." / "assets" / "png"}) {
    ec.clear();
    if (fs::is_directory(c, ec)) return c.lexically_normal();
  }
  return fs::path("assets/png");
}

inline std::string queryDxgiAdapterName() {
#ifdef _WIN32
  IDXGIFactory4 *factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) return {};
  SIZE_T best_vram = 0; std::string best_name; IDXGIAdapter1 *raw = nullptr;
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
    raw->Release(); raw = nullptr;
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

  GpuOffscreenContext(bool debug_gpu, std::string requested_driver, fs::path shader_dir,
                      int width = kCaptureWidth, int height = kCaptureHeight, const char *title = "VisualProofCapture")
      : requested_driver_(std::move(requested_driver)), debug_mode_(debug_gpu), shader_dir_(std::move(shader_dir)) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      throw std::runtime_error(std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError());
    video_initialized_ = true;
    SDL_GetLogOutputFunction(&prev_log_fn_, &prev_log_userdata_);
    prev_gpu_priority_ = SDL_GetLogPriority(SDL_LOG_CATEGORY_GPU);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
    SDL_SetLogOutputFunction(&GpuOffscreenContext::logHook, this);
    log_hook_installed_ = true;
    window_ = SDL_CreateWindow(title, width, height, SDL_WINDOW_HIDDEN);
    if (!window_) { shutdown(); throw std::runtime_error(std::string("SDL_CreateWindow failed: ") + SDL_GetError()); }
    initializeDevice();
  }
  ~GpuOffscreenContext() { shutdown(); }
  GpuOffscreenContext(const GpuOffscreenContext &) = delete;
  GpuOffscreenContext &operator=(const GpuOffscreenContext &) = delete;

  void initializeDevice() {
    if (device.isValid()) return;
    if (!device.initialize({.debug_mode = debug_mode_, .driver_name = requested_driver_}))
      throw std::runtime_error(std::string("GpuDevice::initialize failed: ") + SDL_GetError());
    if (!pipelines.initialize(device.handle(), shader_dir_)) { device.shutdown(); throw std::runtime_error("GpuPipelineCache::initialize failed"); }
    if (!staging.initialize(device.handle())) { pipelines.shutdown(); device.shutdown(); throw std::runtime_error("GpuStagingRing::initialize failed"); }
    driver_name = std::string(device.getDriverName()); dxgi_adapter = queryDxgiAdapterName();
  }
  void shutdownDevice() noexcept { if (device.isValid()) (void)device.waitForIdle(); staging.shutdown(); pipelines.shutdown(); device.shutdown(); }
  void shutdown() noexcept {
    shutdownDevice();
    if (window_) { SDL_DestroyWindow(window_); window_ = nullptr; }
    if (log_hook_installed_) { SDL_SetLogOutputFunction(prev_log_fn_, prev_log_userdata_); SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_gpu_priority_); log_hook_installed_ = false; }
    if (video_initialized_) { SDL_QuitSubSystem(SDL_INIT_VIDEO); video_initialized_ = false; }
  }

  [[nodiscard]] SDL_Window *window() const noexcept { return window_; }

  void submitAndWait(SDL_GPUCommandBuffer *cmd) const {
    if (!cmd) throw std::runtime_error("submitAndWait called with null command buffer");
    Rendering::GpuFence fence(device.handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    if (!fence) throw std::runtime_error(std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") + SDL_GetError());
    SDL_GPUFence *raw = fence.get();
    if (!SDL_WaitForGPUFences(device.handle(), true, &raw, 1u))
      throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError());
  }

  void renderMapFrameAndWait(Rendering::MapRenderer &renderer, const Domain::ChunkedMap &map,
                             Rendering::RenderState &state, int vw, int vh, const Rendering::AnimationTicks &ticks) {
    staging.reset();
    if (!staging.mapBatch(true)) throw std::runtime_error("GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (!cmd) { staging.unmapAll(); throw std::runtime_error(std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError()); }
    Rendering::GpuFrameContext fc; fc.beginFrame(device.handle(), cmd, &staging);
    renderer.render(fc, map, state, vw, vh, ticks);
    fc.endFrame(); staging.unmapAll(); submitAndWait(cmd);
  }

  std::vector<uint8_t> readTextureTopDown(SDL_GPUTexture *tex, int w, int h) {
    std::vector<uint8_t> rgba;
    if (!Rendering::GpuReadback::downloadTextureRgba(device, tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h), rgba))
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
  static void SDLCALL logHook(void *ud, int cat, SDL_LogPriority prio, const char *msg) {
    if (auto *self = static_cast<GpuOffscreenContext *>(ud)) self->onLog(cat, prio, msg);
  }
  void onLog(int cat, SDL_LogPriority prio, const char *msg) noexcept {
    if (prev_log_fn_) prev_log_fn_(prev_log_userdata_, cat, prio, msg);
    if (cat != SDL_LOG_CATEGORY_GPU || !msg) return;
    const std::string_view sv(msg);
    bool issue = (prio >= SDL_LOG_PRIORITY_ERROR);
    if (!issue && prio == SDL_LOG_PRIORITY_WARN && sv.find("WinPixEventRuntime.dll") == std::string_view::npos) {
      issue = sv.find("validation") != std::string_view::npos || sv.find("Validation") != std::string_view::npos ||
              sv.find("D3D12") != std::string_view::npos || sv.find("VUID-") != std::string_view::npos ||
              sv.find("ERROR") != std::string_view::npos || sv.find("WARNING") != std::string_view::npos ||
              sv.find("SDL_GPU") != std::string_view::npos || sv.find("GPU") != std::string_view::npos;
    }
    if (!issue) return;
    try { std::lock_guard<std::mutex> lock(log_mutex_); validation_messages_.push_back(msg); } catch (...) {}
  }
};

inline void saveTopDownPng(const fs::path &path, const std::vector<uint8_t> &rgba, int w, int h) {
  const std::string utf8 = Utils::fromUtf8Path(path);
  if (!stbi_write_png(utf8.c_str(), w, h, 4, rgba.data(), w * 4))
    throw std::runtime_error("stbi_write_png failed: " + utf8);
}

inline std::pair<size_t, int> compareRgbaPixels(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  size_t diff = 0; int max_delta = 0;
  for (size_t i = 0, n = std::min(a.size(), b.size()) / 4u; i < n; ++i) {
    const int md = std::max({std::abs(int(a[i * 4]) - int(b[i * 4])), std::abs(int(a[i * 4 + 1]) - int(b[i * 4 + 1])),
                             std::abs(int(a[i * 4 + 2]) - int(b[i * 4 + 2])), std::abs(int(a[i * 4 + 3]) - int(b[i * 4 + 3]))});
    if (md > 0) { ++diff; max_delta = std::max(max_delta, md); }
  }
  return {diff, max_delta};
}

inline void drainSprites(GpuOffscreenContext &gpu, Services::SpriteManager &sm, Rendering::MapRenderer &renderer,
                         const Domain::ChunkedMap &map, Rendering::RenderState &state,
                         const Rendering::AnimationTicks &ticks, int w = kCaptureWidth, int h = kCaptureHeight) {
  for (int iter = 0, idle = 0; iter < 500; ++iter) {
    gpu.renderMapFrameAndWait(renderer, map, state, w, h, ticks);
    if ((idle = (sm.processAsyncLoads() == 0) ? (idle + 1) : 0) >= 16) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  gpu.renderMapFrameAndWait(renderer, map, state, w, h, ticks);
}

} // namespace VisualProof
