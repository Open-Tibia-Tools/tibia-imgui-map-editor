#pragma once

#include "IO/ISpriteSource.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Services/StoragePaths.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace OverlayGlTests {

inline void requireCheck(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

struct GpuHarness {
  TestSupport::GpuTestContext ctx{true};
  MapEditor::Rendering::GpuPipelineCache pipelines;
  MapEditor::Rendering::GpuStagingRing staging;

  explicit GpuHarness(const std::filesystem::path &shader_dir = {}) {
    const std::filesystem::path resolved_dir =
        shader_dir.empty()
            ? MapEditor::Services::StoragePaths{}.findBundledShadersDir()
            : shader_dir;
    requireCheck(pipelines.initialize(ctx.device().handle(), resolved_dir),
                 "GpuPipelineCache::initialize failed");
    requireCheck(staging.initialize(ctx.device().handle()),
                 "GpuStagingRing::initialize failed");
  }

  ~GpuHarness() {
    staging.shutdown();
    pipelines.shutdown();
  }

  GpuHarness(const GpuHarness &) = delete;
  GpuHarness &operator=(const GpuHarness &) = delete;

  [[nodiscard]] MapEditor::Rendering::GpuDevice &device() noexcept {
    return ctx.device();
  }

  template <typename Fn>
  void runSingleFrame(Fn &&fn) {
    staging.reset();
    requireCheck(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    MapEditor::Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging);
    fn(frame, cmd);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);
  }

  template <typename Fn>
  void runSingleFrame(const MapEditor::Rendering::GpuRenderTarget &target,
                      Fn &&fn) {
    staging.reset();
    requireCheck(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    MapEditor::Rendering::GpuFrameContext frame;
    frame.beginFrame(ctx.device().handle(), cmd, &staging, target.texture(),
                     static_cast<uint32_t>(target.getWidth()),
                     static_cast<uint32_t>(target.getHeight()),
                     target.format());
    fn(frame, cmd);
    frame.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);
  }

  [[nodiscard]] std::vector<uint8_t>
  readRgba(const MapEditor::Rendering::GpuRenderTarget &target) {
    std::vector<uint8_t> out;
    requireCheck(target.isValid(), "Cannot read invalid GpuRenderTarget");
    requireCheck(
        MapEditor::Rendering::GpuReadback::downloadTextureRgba(
            ctx.device(), target.texture(),
            static_cast<uint32_t>(target.getWidth()),
            static_cast<uint32_t>(target.getHeight()), out),
        "GpuReadback::downloadTextureRgba failed");
    return out;
  }

  void assertZeroValidationErrors() const { ctx.assertZeroValidationErrors(); }
};

struct OffscreenTarget {
  MapEditor::Rendering::GpuDevice *device = nullptr;
  MapEditor::Rendering::GpuRenderTarget target;
  int w = 0;
  int h = 0;

  OffscreenTarget(MapEditor::Rendering::GpuDevice &dev, int width, int height,
                  float clear_r = 0.0f, float clear_g = 0.0f,
                  float clear_b = 0.0f, float clear_a = 1.0f)
      : device(&dev), target(dev.handle()), w(width), h(height) {
    target.setClearColorHint(clear_r, clear_g, clear_b, clear_a);
    requireCheck(target.resize(width, height),
                 "OffscreenTarget GpuRenderTarget::resize failed");
  }

  OffscreenTarget(const OffscreenTarget &) = delete;
  OffscreenTarget &operator=(const OffscreenTarget &) = delete;

  void clear(const TestSupport::GpuTestContext &ctx, float r, float g, float b,
             float a) {
    target.setClearColorHint(r, g, b, a);
    target.reset();
    requireCheck(target.resize(w, h),
                 "OffscreenTarget GpuRenderTarget::resize failed on clear");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    const SDL_GPUColorTargetInfo ct =
        target.makeClearColorTargetInfo(r, g, b, a, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    requireCheck(rp != nullptr, "SDL_BeginGPURenderPass failed on clear");
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  [[nodiscard]] std::vector<uint8_t> readRgba() const {
    std::vector<uint8_t> buf;
    requireCheck(device != nullptr && target.isValid(),
                 "OffscreenTarget invalid on readRgba");
    requireCheck(
        MapEditor::Rendering::GpuReadback::downloadTextureRgba(
            *device, target.texture(), static_cast<uint32_t>(w),
            static_cast<uint32_t>(h), buf),
        "OffscreenTarget GpuReadback failed");
    return buf;
  }
};

[[nodiscard]] inline std::array<uint8_t, 4>
sampleTopDownRgba(const std::vector<uint8_t> &rgba, int w, int h, int x,
                  int y) {
  requireCheck(x >= 0 && x < w && y >= 0 && y < h,
               "sampleTopDownRgba coordinates out of bounds");
  const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) +
                      static_cast<size_t>(x)) *
                     4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]};
}

[[nodiscard]] inline std::array<uint8_t, 3>
sampleTopDownRgb(const std::vector<uint8_t> &rgba, int w, int h, int x, int y) {
  const auto px = sampleTopDownRgba(rgba, w, h, x, y);
  return {px[0], px[1], px[2]};
}

[[nodiscard]] inline size_t
countRgbaDiffs(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b,
               int tol = 0) {
  requireCheck(a.size() == b.size(), "countRgbaDiffs buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (std::abs(int(a[i]) - int(b[i])) > tol ||
        std::abs(int(a[i + 1]) - int(b[i + 1])) > tol ||
        std::abs(int(a[i + 2]) - int(b[i + 2])) > tol ||
        std::abs(int(a[i + 3]) - int(b[i + 3])) > tol) {
      ++diffs;
    }
  }
  return diffs;
}

struct SolidSpriteSource final : public MapEditor::IO::ISpriteSource {
  std::unordered_map<uint32_t, MapEditor::IO::DecodedSprite> sprites;
  uint32_t max_id = 0;

  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    MapEditor::IO::DecodedSprite sp;
    sp.width = 32;
    sp.height = 32;
    sp.rgba_data.resize(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      sp.rgba_data[i * 4 + 0] = r;
      sp.rgba_data[i * 4 + 1] = g;
      sp.rgba_data[i * 4 + 2] = b;
      sp.rgba_data[i * 4 + 3] = a;
    }
    sprites[id] = std::move(sp);
    max_id = std::max(max_id, id);
  }

  uint32_t getSpriteCount() const override { return max_id; }
  uint32_t getSignature() const override { return 0xABCDu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32u, 32u};
  }
  std::optional<MapEditor::IO::DecodedSprite>
  loadDecodedSprite(uint32_t id) override {
    auto it = sprites.find(id);
    return it == sprites.end()
               ? std::nullopt
               : std::optional<MapEditor::IO::DecodedSprite>(it->second);
  }
};

} // namespace OverlayGlTests
