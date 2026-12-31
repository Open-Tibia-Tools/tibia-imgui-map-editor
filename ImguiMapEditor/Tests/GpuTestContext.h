#pragma once

#include "Rendering/Core/GpuDevice.h"
#include <SDL3/SDL_log.h>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

namespace TestSupport {

class GpuValidationLogCapture {
public:
  GpuValidationLogCapture();
  ~GpuValidationLogCapture();

  GpuValidationLogCapture(const GpuValidationLogCapture &) = delete;
  GpuValidationLogCapture &operator=(const GpuValidationLogCapture &) = delete;

  [[nodiscard]] std::vector<std::string> validationMessages() const;
  [[nodiscard]] size_t validationErrorCount() const;
  void clearValidationMessages();
  void assertNoValidationErrors() const;
  void assertZeroValidationErrors() const { assertNoValidationErrors(); }

private:
  static void SDLCALL logHook(void *userdata, int category,
                              SDL_LogPriority priority, const char *message);
  void onLog(int category, SDL_LogPriority priority,
             const char *message) noexcept;

  SDL_LogOutputFunction prev_log_fn_ = nullptr;
  void *prev_log_userdata_ = nullptr;
  SDL_LogPriority prev_gpu_priority_ = SDL_LOG_PRIORITY_INFO;
  bool log_hook_installed_ = false;
  bool video_initialized_ = false;

  mutable std::mutex mutex_;
  std::vector<std::string> validation_messages_;
};

class GpuTestContext {
public:
  explicit GpuTestContext(bool debug_mode = true, std::string driver_name = {});
  ~GpuTestContext();

  GpuTestContext(const GpuTestContext &) = delete;
  GpuTestContext &operator=(const GpuTestContext &) = delete;

  [[nodiscard]] MapEditor::Rendering::GpuDevice &device() noexcept {
    return device_;
  }
  [[nodiscard]] const MapEditor::Rendering::GpuDevice &device() const noexcept {
    return device_;
  }

  [[nodiscard]] std::vector<std::string> validationMessages() const {
    return validation_.validationMessages();
  }
  [[nodiscard]] size_t validationErrorCount() const {
    return validation_.validationErrorCount();
  }
  void clearValidationMessages() { validation_.clearValidationMessages(); }
  void assertNoValidationErrors() const { validation_.assertNoValidationErrors(); }
  void assertZeroValidationErrors() const { validation_.assertZeroValidationErrors(); }

  [[nodiscard]] SDL_GPUCommandBuffer *acquireCommandBuffer() const;
  void submitAndWait(SDL_GPUCommandBuffer *cmd) const;

private:
  GpuValidationLogCapture validation_;
  MapEditor::Rendering::GpuDevice device_;
};

} // namespace TestSupport
