#include "Tests/GpuTestContext.h"

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL.h>
#include <stdexcept>
#include <string_view>

namespace TestSupport {

namespace {

[[nodiscard]] const char *priorityName(SDL_LogPriority p) noexcept {
  switch (p) {
  case SDL_LOG_PRIORITY_TRACE:
    return "TRACE";
  case SDL_LOG_PRIORITY_VERBOSE:
    return "VERBOSE";
  case SDL_LOG_PRIORITY_DEBUG:
    return "DEBUG";
  case SDL_LOG_PRIORITY_INFO:
    return "INFO";
  case SDL_LOG_PRIORITY_WARN:
    return "WARN";
  case SDL_LOG_PRIORITY_ERROR:
    return "ERROR";
  case SDL_LOG_PRIORITY_CRITICAL:
    return "CRITICAL";
  default:
    return "UNKNOWN";
  }
}

[[nodiscard]] bool isValidationIssue(SDL_LogPriority priority,
                                     std::string_view msg) noexcept {
  if (priority >= SDL_LOG_PRIORITY_ERROR) {
    return true;
  }
  if (priority == SDL_LOG_PRIORITY_WARN) {
    if (msg.find("WinPixEventRuntime.dll") != std::string_view::npos) {
      return false;
    }
    return msg.find("validation") != std::string_view::npos ||
           msg.find("Validation") != std::string_view::npos ||
           msg.find("D3D12") != std::string_view::npos ||
           msg.find("VUID-") != std::string_view::npos ||
           msg.find("ERROR") != std::string_view::npos ||
           msg.find("WARNING") != std::string_view::npos ||
           msg.find("SDL_GPU") != std::string_view::npos ||
           msg.find("GPU") != std::string_view::npos ||
           msg.find("Metal") != std::string_view::npos;
  }
  return false;
}

} // namespace

GpuTestContext::GpuTestContext(bool debug_mode, std::string driver_name) {
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
    throw std::runtime_error(
        std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError());
  }
  video_initialized_ = true;

  SDL_GetLogOutputFunction(&prev_log_fn_, &prev_log_userdata_);
  prev_gpu_priority_ = SDL_GetLogPriority(SDL_LOG_CATEGORY_GPU);
  SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
  SDL_SetLogOutputFunction(&GpuTestContext::logHook, this);
  log_hook_installed_ = true;

  MapEditor::Rendering::GpuDevice::Options opts;
  opts.debug_mode = debug_mode;
  opts.driver_name = std::move(driver_name);
  opts.prefer_low_power = false;

  if (!device_.initialize(opts)) {
    const std::string err = SDL_GetError();
    if (log_hook_installed_) {
      SDL_SetLogOutputFunction(prev_log_fn_, prev_log_userdata_);
      SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_gpu_priority_);
      log_hook_installed_ = false;
    }
    if (video_initialized_) {
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
      video_initialized_ = false;
    }
    throw std::runtime_error("GpuDevice::initialize failed: " + err);
  }
}

GpuTestContext::~GpuTestContext() {
  device_.shutdown();
  if (log_hook_installed_) {
    SDL_SetLogOutputFunction(prev_log_fn_, prev_log_userdata_);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_gpu_priority_);
    log_hook_installed_ = false;
  }
  if (video_initialized_) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    video_initialized_ = false;
  }
}

void SDLCALL GpuTestContext::logHook(void *userdata, int category,
                                     SDL_LogPriority priority,
                                     const char *message) {
  auto *self = static_cast<GpuTestContext *>(userdata);
  if (self != nullptr) {
    self->onLog(category, priority, message);
  }
}

void GpuTestContext::onLog(int category, SDL_LogPriority priority,
                           const char *message) noexcept {
  if (prev_log_fn_ != nullptr) {
    prev_log_fn_(prev_log_userdata_, category, priority, message);
  }

  if (category != SDL_LOG_CATEGORY_GPU || message == nullptr) {
    return;
  }

  const std::string_view msg_view(message);
  if (!isValidationIssue(priority, msg_view)) {
    return;
  }

  try {
    std::lock_guard<std::mutex> lock(mutex_);
    validation_messages_.push_back(std::string("[") + priorityName(priority) +
                                   "] " + message);
  } catch (...) {
  }
}

std::vector<std::string> GpuTestContext::validationMessages() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return validation_messages_;
}

size_t GpuTestContext::validationErrorCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return validation_messages_.size();
}

void GpuTestContext::clearValidationMessages() {
  std::lock_guard<std::mutex> lock(mutex_);
  validation_messages_.clear();
}

void GpuTestContext::assertNoValidationErrors() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (validation_messages_.empty()) {
    return;
  }
  std::string joined = "SDL_GPU validation errors detected (" +
                       std::to_string(validation_messages_.size()) + "):\n";
  for (const std::string &msg : validation_messages_) {
    joined += "  " + msg + "\n";
  }
  throw std::runtime_error(joined);
}

SDL_GPUCommandBuffer *GpuTestContext::acquireCommandBuffer() const {
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_.handle());
  if (cmd == nullptr) {
    throw std::runtime_error(
        std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
  }
  return cmd;
}

void GpuTestContext::submitAndWait(SDL_GPUCommandBuffer *cmd) const {
  if (cmd == nullptr) {
    throw std::runtime_error("submitAndWait called with null command buffer");
  }
  SDL_GPUDevice *raw = device_.handle();
  MapEditor::Rendering::GpuFence fence(
      raw, SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
  if (!fence) {
    throw std::runtime_error(
        std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") +
        SDL_GetError());
  }
  SDL_GPUFence *raw_fence = fence.get();
  if (!SDL_WaitForGPUFences(raw, true, &raw_fence, 1u)) {
    throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") +
                             SDL_GetError());
  }
}

} // namespace TestSupport
