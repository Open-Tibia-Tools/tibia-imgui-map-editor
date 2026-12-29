#include "Tests/GpuTestContext.h"

#include "Domain/ChunkedMap.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuShaderLoader.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Core/GpuTexture.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/TextureAtlas.h"
#include "Services/StoragePaths.h"

#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Rendering;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct ColorVertex {
  float x;
  float y;
  float r;
  float g;
  float b;
  float a;
};
static_assert(sizeof(ColorVertex) == 24);

std::array<uint8_t, 4> sampleRgba(const std::vector<uint8_t> &rgba, uint32_t w,
                                  uint32_t h, uint32_t x, uint32_t y) {
  require(x < w && y < h, "sampleRgba coordinates out of bounds");
  const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]};
}

bool nearRgba(const std::array<uint8_t, 4> &px, uint8_t r, uint8_t g, uint8_t b,
              uint8_t a, int tol = 2) {
  return std::abs(int(px[0]) - int(r)) <= tol &&
         std::abs(int(px[1]) - int(g)) <= tol &&
         std::abs(int(px[2]) - int(b)) <= tol &&
         std::abs(int(px[3]) - int(a)) <= tol;
}

void testDevicePropertiesAndSamplers(TestSupport::GpuTestContext &ctx) {
  GpuDevice &dev = ctx.device();
  require(dev.isValid(), "GpuDevice must be valid after initialize");
  require(!dev.getDriverName().empty(), "Driver name must be non-empty");
  require(dev.getShaderFormats() != SDL_GPU_SHADERFORMAT_INVALID,
          "Supported shader formats must be non-zero");
  require(dev.nearestClamp() != nullptr, "nearestClamp sampler must be valid");
  require(dev.linearClamp() != nullptr, "linearClamp sampler must be valid");
  require(dev.waitForIdle(), "waitForIdle must succeed");

  std::cout << "[PASS] GpuDevice lifecycle & shared samplers (driver="
            << dev.getDriverName() << ")\n";
}

void testPipelineCacheCreation(TestSupport::GpuTestContext &ctx,
                               GpuPipelineCache &cache) {
  const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
  require(cache.initialize(ctx.device().handle(), shader_dir),
          "GpuPipelineCache::initialize failed");

  constexpr std::array<PipelineId, 10> kAllPipelines = {
      PipelineId::ColorOverlay,
      PipelineId::LightOverlayMultiply,
      PipelineId::Minimap,
      PipelineId::SilhouetteOverlay,
      PipelineId::SpriteBatchPreserveDest,
      PipelineId::SpriteBatchAccumulate,
      PipelineId::TileBatchPreserveDest,
      PipelineId::TileBatchAccumulate,
      PipelineId::TileMaskOverlay,
      PipelineId::FloorFade,
  };

  for (PipelineId id : kAllPipelines) {
    SDL_GPUGraphicsPipeline *pso =
        cache.getOrCreate(id, GpuRenderTarget::FORMAT);
    require(pso != nullptr, "Failed to create PSO for PipelineId " +
                                std::to_string(static_cast<int>(id)));
    SDL_GPUGraphicsPipeline *cached =
        cache.getOrCreate(id, GpuRenderTarget::FORMAT);
    require(cached == pso, "GpuPipelineCache must return cached PSO pointer");
  }

  SDL_GPUComputePipeline *compute_pso =
      cache.getOrCreateCompute(ComputeShaderId::TilePatch);
  require(compute_pso != nullptr,
          "Failed to create ComputeShaderId::TilePatch PSO");
  require(cache.getOrCreateCompute(ComputeShaderId::TilePatch) == compute_pso,
          "GpuPipelineCache must return cached compute PSO pointer");

  std::cout << "[PASS] GpuPipelineCache created all " << kAllPipelines.size()
            << " graphics PSOs + TilePatch compute PSO cleanly\n";
}

void testRenderTargetDrawAndReadback(TestSupport::GpuTestContext &ctx,
                                      GpuPipelineCache &cache) {
  SDL_GPUDevice *raw_dev = ctx.device().handle();

  GpuRenderTarget target(raw_dev);
  require(!target.resize(0, 0), "0x0 resize must return false");
  require(!target.resize(0, 64), "0x64 resize must return false");
  require(!target.resize(64, 0), "64x0 resize must return false");
  require(!target.resize(64, 64, 0.0f, 64.0f),
          "0 logical width resize must return false");
  require(!target.isValid(), "Target must remain invalid after 0x0 guard");

  constexpr int kWidth = 64;
  constexpr int kHeight = 64;
  target.setClearColorHint(0.0f, 0.0f, 128.0f / 255.0f, 1.0f);
  require(target.resize(kWidth, kHeight), "64x64 resize failed");
  require(target.isValid(), "Target must be valid after 64x64 resize");
  require(target.getWidth() == kWidth && target.getHeight() == kHeight,
          "Target physical dimensions mismatch");

  const glm::vec4 top_left =
      target.getProjection() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  const glm::vec4 bot_right = target.getProjection() *
                              glm::vec4(static_cast<float>(kWidth),
                                        static_cast<float>(kHeight), 0.0f,
                                        1.0f);
  require(std::abs(top_left.x + 1.0f) < 1e-5f &&
              std::abs(top_left.y - 1.0f) < 1e-5f,
          "Ortho top-left projection mismatch");
  require(std::abs(bot_right.x - 1.0f) < 1e-5f &&
              std::abs(bot_right.y + 1.0f) < 1e-5f,
          "Ortho bottom-right projection mismatch");

  // Solid green quad covering [16, 16]..[48, 48]
  constexpr std::array<ColorVertex, 6> kQuad = {{
      {16.0f, 16.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {48.0f, 16.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {48.0f, 48.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {16.0f, 16.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {48.0f, 48.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {16.0f, 48.0f, 0.0f, 1.0f, 0.0f, 1.0f},
  }};
  constexpr uint32_t kVertexBytes =
      static_cast<uint32_t>(sizeof(ColorVertex) * kQuad.size());

  SDL_GPUBufferCreateInfo vb_info{};
  vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  vb_info.size = kVertexBytes;
  GpuBuffer vertex_buf(raw_dev, SDL_CreateGPUBuffer(raw_dev, &vb_info));
  require(vertex_buf.isValid(), "Failed to create vertex buffer");

  GpuStagingRing staging;
  require(staging.initialize(raw_dev), "GpuStagingRing::initialize failed");
  require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
  const auto alloc = staging.allocate(kVertexBytes, 16u);
  require(alloc.isValid(), "GpuStagingRing::allocate failed");
  std::memcpy(alloc.cpu_ptr, kQuad.data(), kVertexBytes);
  staging.unmapAll();

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(raw_dev);
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");

  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  require(copy_pass != nullptr, "SDL_BeginGPUCopyPass failed");
  SDL_GPUTransferBufferLocation src_loc{alloc.transfer_buffer, alloc.offset};
  SDL_GPUBufferRegion dst_reg{vertex_buf.get(), 0u, kVertexBytes};
  SDL_UploadToGPUBuffer(copy_pass, &src_loc, &dst_reg, false);
  SDL_EndGPUCopyPass(copy_pass);

  const SDL_GPUColorTargetInfo color_target =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 128.0f / 255.0f, 1.0f, true);
  SDL_GPURenderPass *render_pass =
      SDL_BeginGPURenderPass(cmd, &color_target, 1u, nullptr);
  require(render_pass != nullptr, "SDL_BeginGPURenderPass failed");

  SDL_GPUGraphicsPipeline *pso =
      cache.getOrCreate(PipelineId::ColorOverlay, target.format());
  require(pso != nullptr, "ColorOverlay PSO missing");
  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  const glm::mat4 mvp = target.getProjection();
  SDL_PushGPUVertexUniformData(cmd, 0u, &mvp, sizeof(mvp));

  const SDL_GPUBufferBinding vb_binding{vertex_buf.get(), 0u};
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, static_cast<Uint32>(kQuad.size()), 1u, 0u,
                        0u);
  SDL_EndGPURenderPass(render_pass);

  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");

  std::vector<uint8_t> rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                           kWidth, kHeight, rgba),
          "GpuReadback::downloadTextureRgba failed");
  require(rgba.size() == static_cast<size_t>(kWidth) * kHeight * 4u,
          "Readback buffer size mismatch");

  const auto corner = sampleRgba(rgba, kWidth, kHeight, 4u, 4u);
  const auto center = sampleRgba(rgba, kWidth, kHeight, 32u, 32u);
  require(nearRgba(corner, 0, 0, 128, 255),
          "Corner clear pixel mismatch: got (" + std::to_string(corner[0]) +
              "," + std::to_string(corner[1]) + "," +
              std::to_string(corner[2]) + "," + std::to_string(corner[3]) +
              ")");
  require(nearRgba(center, 0, 255, 0, 255),
          "Center quad pixel mismatch: got (" + std::to_string(center[0]) +
              "," + std::to_string(center[1]) + "," +
              std::to_string(center[2]) + "," + std::to_string(center[3]) +
              ")");

  staging.reset();
  std::cout << "[PASS] GpuRenderTarget 0x0 guard, ColorOverlay draw, and "
               "GpuReadback\n";
}

void testStagingRingOverflowAndReset(TestSupport::GpuTestContext &ctx) {
  GpuStagingRing ring;
  require(ring.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");
  require(ring.chunkCount() == 1u, "Initial chunk count must be 1");

  require(ring.mapBatch(true), "mapBatch failed");

  constexpr uint32_t kFiveMiB = 5u * 1024u * 1024u;
  constexpr uint32_t kTenMiB = 10u * 1024u * 1024u;

  const auto a1 = ring.allocate(kFiveMiB, 16u);
  require(a1.isValid() && a1.offset == 0u, "First 5 MiB alloc failed");
  static_cast<uint8_t *>(a1.cpu_ptr)[0] = 0x11u;

  const auto a2 = ring.allocate(kFiveMiB, 16u);
  require(a2.isValid(), "Second 5 MiB overflow alloc failed");
  require(ring.chunkCount() == 2u, "Expected 2 chunks after 10 MiB total");
  static_cast<uint8_t *>(a2.cpu_ptr)[0] = 0x22u;

  const auto a3 = ring.allocate(kTenMiB, 64u);
  require(a3.isValid(), "Single 10 MiB oversized alloc failed");
  require(ring.chunkCount() == 3u, "Expected 3 chunks after 10 MiB alloc");
  static_cast<uint8_t *>(a3.cpu_ptr)[kTenMiB - 1u] = 0x33u;

  ring.reset();
  require(ring.chunkCount() == 1u,
          "reset() must free overflow chunks back to 1 chunk");
  require(ring.mapBatch(true), "mapBatch after reset() failed");
  const auto post_reset = ring.allocate(64u, 16u);
  require(post_reset.isValid() && post_reset.offset == 0u,
          "reset() must rewind staging offset back to 0");
  ring.unmapAll();

  std::cout << "[PASS] GpuStagingRing >8 MiB overflow & reset()\n";
}

void testFrameContextDeferredUpload(TestSupport::GpuTestContext &ctx) {
  SDL_GPUDevice *raw_dev = ctx.device().handle();

  constexpr uint32_t kTexW = 16u;
  constexpr uint32_t kTexH = 16u;
  constexpr uint32_t kByteSize = kTexW * kTexH * 4u;

  GpuTexture tex;
  require(tex.create2D(raw_dev, kTexW, kTexH,
                       SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                       SDL_GPU_TEXTUREUSAGE_SAMPLER),
          "GpuTexture::create2D failed");

  GpuStagingRing staging;
  require(staging.initialize(raw_dev), "GpuStagingRing::initialize failed");
  require(staging.mapBatch(true), "mapBatch failed");

  const auto alloc = staging.allocate(kByteSize, 512u);
  require(alloc.isValid(), "Staging allocate failed");
  auto *bytes = static_cast<uint8_t *>(alloc.cpu_ptr);
  for (uint32_t i = 0; i < kTexW * kTexH; ++i) {
    bytes[i * 4 + 0] = 200u;
    bytes[i * 4 + 1] = 100u;
    bytes[i * 4 + 2] = 50u;
    bytes[i * 4 + 3] = 255u;
  }

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(raw_dev);
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");

  bool upload_ran = false;
  GpuFrameContext frame;
  frame.beginFrame(raw_dev, cmd, &staging);
  frame.enqueueOverlayUpload(
      [&tex, &upload_ran, alloc, kTexW, kTexH](SDL_GPUCopyPass *copy_pass,
                                               GpuStagingRing &) {
        upload_ran = true;
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = alloc.transfer_buffer;
        src.offset = alloc.offset;
        src.pixels_per_row = kTexW;
        src.rows_per_layer = kTexH;

        SDL_GPUTextureRegion dst{};
        dst.texture = tex.handle();
        dst.w = kTexW;
        dst.h = kTexH;
        dst.d = 1u;
        SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
      });
  require(!upload_ran, "Overlay upload callback must remain deferred until flush");
  require(frame.flushPendingOverlayUploads(),
          "flushPendingOverlayUploads failed");
  require(upload_ran, "flushPendingOverlayUploads must execute queued upload");
  frame.endFrame();

  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");

  std::vector<uint8_t> readback;
  require(GpuReadback::downloadTextureRgba(ctx.device(), tex.handle(), kTexW,
                                           kTexH, readback),
          "Readback after deferred upload failed");
  const auto px = sampleRgba(readback, kTexW, kTexH, 8u, 8u);
  require(nearRgba(px, 200, 100, 50, 255, 0),
          "Deferred upload pixel mismatch");

  staging.reset();
  std::cout << "[PASS] GpuFrameContext deferred overlay upload flush\n";
}

void testSpriteUploadStagerAndTextureArray(TestSupport::GpuTestContext &ctx) {
  SDL_GPUDevice *raw_dev = ctx.device().handle();

  constexpr uint32_t kAtlasW = 64u;
  constexpr uint32_t kAtlasH = 64u;
  constexpr uint32_t kSpriteSize = 32u;

  GpuTexture atlas;
  require(atlas.create2DArray(raw_dev, kAtlasW, kAtlasH, 2u,
                              SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER),
          "GpuTexture::create2DArray failed");

  std::vector<uint8_t> red_sprite(kSpriteSize * kSpriteSize * 4u);
  std::vector<uint8_t> cyan_sprite(kSpriteSize * kSpriteSize * 4u);
  for (size_t i = 0; i < kSpriteSize * kSpriteSize; ++i) {
    red_sprite[i * 4 + 0] = 255u;
    red_sprite[i * 4 + 1] = 20u;
    red_sprite[i * 4 + 2] = 40u;
    red_sprite[i * 4 + 3] = 255u;

    cyan_sprite[i * 4 + 0] = 10u;
    cyan_sprite[i * 4 + 1] = 220u;
    cyan_sprite[i * 4 + 2] = 240u;
    cyan_sprite[i * 4 + 3] = 255u;
  }

  SpriteUploadStager stager;
  require(stager.initialize(raw_dev, 64u * 1024u),
          "SpriteUploadStager::initialize failed");
  require(stager.beginBatch(true), "SpriteUploadStager::beginBatch failed");
  require(stager.stageRegion(atlas.handle(), 0u, 0u, kSpriteSize, kSpriteSize,
                             red_sprite.data(), 4u, 0u, 0u),
          "stageRegion layer 0 failed");
  require(stager.stageRegion(atlas.handle(), 32u, 32u, kSpriteSize, kSpriteSize,
                             cyan_sprite.data(), 4u, 1u, 0u),
          "stageRegion layer 1 failed");
  require(stager.pendingCount() == 2u, "Expected 2 staged sprite uploads");

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(raw_dev);
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  require(copy_pass != nullptr, "SDL_BeginGPUCopyPass failed");
  stager.flush(copy_pass);
  SDL_EndGPUCopyPass(copy_pass);
  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");

  std::vector<uint8_t> layer0_rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), atlas.handle(),
                                           kAtlasW, kAtlasH, layer0_rgba, 0u),
          "Readback layer 0 failed");
  const auto p0 = sampleRgba(layer0_rgba, kAtlasW, kAtlasH, 16u, 16u);
  require(nearRgba(p0, 255, 20, 40, 255, 0),
          "SpriteUploadStager layer 0 pixel mismatch");

  std::vector<uint8_t> layer1_rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), atlas.handle(),
                                           kAtlasW, kAtlasH, layer1_rgba, 1u),
          "Readback layer 1 failed");
  const auto p1 = sampleRgba(layer1_rgba, kAtlasW, kAtlasH, 48u, 48u);
  require(nearRgba(p1, 10, 220, 240, 255, 0),
          "SpriteUploadStager layer 1 pixel mismatch");

  stager.reset();
  std::cout << "[PASS] SpriteUploadStager 2D_ARRAY upload & GpuReadback\n";
}

void testRenderTargetZeroResizeAndRecovery(TestSupport::GpuTestContext &ctx) {
  SDL_GPUDevice *raw_dev = ctx.device().handle();
  GpuRenderTarget target(raw_dev);

  require(target.resize(64, 64), "Initial 64x64 resize failed");
  require(target.isValid() && target.getWidth() == 64 &&
              target.getHeight() == 64,
          "Target must be 64x64 before 0x0 shrink");

  // Minimized window / 0x0 resize must safely fail without crashing or
  // generating SDL_GPU validation errors.
  require(!target.resize(0, 0), "resize(0, 0) on valid target must return false");
  require(!target.resize(0, 128), "resize(0, 128) must return false");
  require(!target.resize(128, 0), "resize(128, 0) must return false");
  require(target.isValid() && target.getWidth() == 64 &&
              target.getHeight() == 64,
          "Failed 0x0 resize must preserve existing valid target");

  target.reset();
  require(!target.resize(0, 0) && !target.isValid(),
          "resize(0, 0) after reset must remain invalid");

  // Recover to 128x128, run a clear pass, and verify readback.
  target.setClearColorHint(180.0f / 255.0f, 90.0f / 255.0f, 45.0f / 255.0f,
                           1.0f);
  require(target.resize(128, 128), "Recovery resize(128, 128) failed");
  require(target.isValid() && target.getWidth() == 128 &&
              target.getHeight() == 128,
          "Recovered target dimensions must be 128x128");

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  const SDL_GPUColorTargetInfo ct = target.makeClearColorTargetInfo(
      180.0f / 255.0f, 90.0f / 255.0f, 45.0f / 255.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed after recovery");
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);

  std::vector<uint8_t> rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                           128u, 128u, rgba),
          "GpuReadback failed after 0x0 -> 128x128 recovery");
  require(rgba.size() == 128u * 128u * 4u,
          "Recovered readback buffer size mismatch");

  const auto corner = sampleRgba(rgba, 128u, 128u, 0u, 0u);
  const auto center = sampleRgba(rgba, 128u, 128u, 64u, 64u);
  require(nearRgba(corner, 180, 90, 45, 255, 1) &&
              nearRgba(center, 180, 90, 45, 255, 1),
          "Recovered clear pass pixel mismatch");
  require(ctx.validationErrorCount() == 0u,
          "0x0 resize & recovery generated SDL_GPU validation errors");

  std::cout << "[PASS] GpuRenderTarget 0x0 resize, 128x128 recovery, and "
               "GpuReadback\n";
}

void testTextureAtlasLazyGrowthAndBlit(TestSupport::GpuTestContext &ctx,
                                       GpuPipelineCache &cache) {
  static_assert(TextureAtlas::INITIAL_LAYERS == 2,
                "Expected TextureAtlas::INITIAL_LAYERS == 2");
  SDL_GPUDevice *raw_dev = ctx.device().handle();

  AtlasManager atlas_mgr;
  require(atlas_mgr.initialize(ctx.device()),
          "AtlasManager::initialize failed");
  require(atlas_mgr.getAllocatedLayerCount() == 2u,
          "Initial allocated atlas layers must be 2");

  SpriteUploadStager stager;
  require(stager.initialize(raw_dev, 4u * 1024u * 1024u),
          "SpriteUploadStager::initialize failed");
  require(stager.beginBatch(true), "SpriteUploadStager::beginBatch failed");

  constexpr int kSpriteDim = 256;
  constexpr size_t kSpritePixels =
      static_cast<size_t>(kSpriteDim) * kSpriteDim;
  std::vector<uint8_t> early_rgba(kSpritePixels * 4u);
  std::vector<uint8_t> filler_rgba(kSpritePixels * 4u);
  std::vector<uint8_t> late_rgba(kSpritePixels * 4u);
  for (size_t i = 0; i < kSpritePixels; ++i) {
    early_rgba[i * 4u + 0u] = 250u;
    early_rgba[i * 4u + 1u] = 30u;
    early_rgba[i * 4u + 2u] = 60u;
    early_rgba[i * 4u + 3u] = 255u;

    filler_rgba[i * 4u + 0u] = 40u;
    filler_rgba[i * 4u + 1u] = 50u;
    filler_rgba[i * 4u + 2u] = 60u;
    filler_rgba[i * 4u + 3u] = 255u;

    late_rgba[i * 4u + 0u] = 20u;
    late_rgba[i * 4u + 1u] = 210u;
    late_rgba[i * 4u + 2u] = 230u;
    late_rgba[i * 4u + 3u] = 255u;
  }

  auto flushStager = [&]() {
    if (stager.pendingCount() == 0u) {
      return;
    }
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed during atlas fill");
    stager.flush(cp);
    SDL_EndGPUCopyPass(cp);
    ctx.submitAndWait(cmd);
    require(stager.beginBatch(true),
            "SpriteUploadStager::beginBatch failed after flush");
  };

  // 256x256 sprites are 8x8 shelf cells: 16x16 = 256 sprites per 4096x4096
  // layer. Filling 2049 sprites forces layer 8 allocation and expansions
  // 2 -> 4 -> 8 -> 16.
  constexpr uint32_t kTotalSprites = 2049u;
  for (uint32_t i = 0u; i < kTotalSprites; ++i) {
    const uint8_t *src = (i == 0u)
                             ? early_rgba.data()
                             : ((i == kTotalSprites - 1u) ? late_rgba.data()
                                                          : filler_rgba.data());
    const AtlasRegion *reg = atlas_mgr.addSpriteFromStager(
        i + 1u, stager, src, kSpriteDim, kSpriteDim);
    require(reg != nullptr,
            "addSpriteFromStager failed at sprite " + std::to_string(i));

    if (i == 511u) {
      require(atlas_mgr.getAllocatedLayerCount() == 2u,
              "Expected 2 allocated layers before layer 2 spill");
    } else if (i == 512u) {
      require(atlas_mgr.getAllocatedLayerCount() == 4u,
              "Expected 2 -> 4 atlas expansion on layer 2");
    } else if (i == 1024u) {
      require(atlas_mgr.getAllocatedLayerCount() == 8u,
              "Expected 4 -> 8 atlas expansion on layer 4");
    } else if (i == 2048u) {
      require(atlas_mgr.getAllocatedLayerCount() == 16u,
              "Expected 8 -> 16 atlas expansion on layer 8");
    }

    if (stager.pendingCount() >= 64u) {
      flushStager();
    }
  }
  flushStager();
  stager.reset();

  require(atlas_mgr.getAllocatedLayerCount() == 16u,
          "Final allocated layer count must be 16");
  const AtlasRegion *early_region = atlas_mgr.getRegion(1u);
  const AtlasRegion *late_region = atlas_mgr.getRegion(kTotalSprites);
  require(early_region != nullptr && early_region->atlas_index == 0u,
          "Early sprite must reside in layer 0");
  require(late_region != nullptr && late_region->atlas_index >= 8u,
          "Late sprite must reside in layer >= 8");

  GpuStagingRing staging;
  require(staging.initialize(raw_dev), "GpuStagingRing::initialize failed");
  SpriteBatch batch;
  require(batch.initialize(ctx.device(), cache, staging),
          "SpriteBatch::initialize failed");

  GpuRenderTarget target(raw_dev);
  require(target.resize(128, 64), "GpuRenderTarget::resize(128, 64) failed");

  require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
  batch.begin(target.getProjection());
  batch.draw(0.0f, 0.0f, 64.0f, 64.0f, *early_region);
  batch.draw(64.0f, 0.0f, 64.0f, 64.0f, *late_region);
  staging.unmapAll();

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "SDL_BeginGPUCopyPass failed for SpriteBatch");
  batch.prepare(cp);
  SDL_EndGPUCopyPass(cp);

  const SDL_GPUColorTargetInfo ct =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed for SpriteBatch");
  batch.record(cmd, rp, atlas_mgr, target.format());
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);

  std::vector<uint8_t> rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), target.texture(),
                                           128u, 64u, rgba),
          "GpuReadback failed for TextureAtlas expansion blit");
  const auto p_early = sampleRgba(rgba, 128u, 64u, 32u, 32u);
  const auto p_late = sampleRgba(rgba, 128u, 64u, 96u, 32u);
  require(nearRgba(p_early, 250, 30, 60, 255, 1),
          "Early layer 0 sprite blit mismatch after 2->4->8->16 expansion");
  require(nearRgba(p_late, 20, 210, 230, 255, 1),
          "Late layer >= 8 sprite blit mismatch");
  require(ctx.validationErrorCount() == 0u,
          "TextureAtlas lazy growth test generated SDL_GPU validation errors");

  batch.shutdown();
  staging.shutdown();
  stager.shutdown();
  atlas_mgr.shutdown();
  std::cout << "[PASS] TextureAtlas lazy growth 2->4->8->16 & SpriteBatch "
               "early/late layer blit\n";
}

void testMinimapRendererEmptyMapReadback(TestSupport::GpuTestContext &ctx,
                                         GpuPipelineCache &cache) {
  GpuStagingRing staging;
  require(staging.initialize(ctx.device().handle()),
          "GpuStagingRing::initialize failed");

  MinimapRenderer minimap;
  require(minimap.initialize(ctx.device(), cache, staging),
          "MinimapRenderer::initialize failed");

  Domain::ChunkedMap empty_map;
  minimap.setMap(&empty_map, nullptr);
  minimap.setFloor(7);
  minimap.setShowAllFloors(true);

  auto updateMinimap = [&](int vw, int vh) {
    staging.reset();
    require(staging.mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    GpuFrameContext frame_ctx;
    frame_ctx.beginFrame(ctx.device().handle(), cmd, &staging);
    minimap.update(frame_ctx, vw, vh);
    frame_ctx.endFrame();
    staging.unmapAll();
    ctx.submitAndWait(cmd);
  };

  updateMinimap(96, 64);

  std::vector<uint8_t> rgba;
  int w = 0;
  int h = 0;
  require(minimap.captureCleanRgba(rgba, w, h),
          "MinimapRenderer::captureCleanRgba failed on empty map (all floors)");
  require(w == 96 && h == 64 &&
              rgba.size() == static_cast<size_t>(w) * h * 4u,
          "Empty minimap readback dimensions mismatch (96x64)");
  require(nearRgba(sampleRgba(rgba, 96u, 64u, 48u, 32u), 0, 0, 0, 255, 0),
          "Empty minimap pixel must be clear black");

  minimap.setShowAllFloors(false);
  updateMinimap(128, 80);
  require(minimap.captureCleanRgba(rgba, w, h),
          "MinimapRenderer::captureCleanRgba failed on empty map (single floor)");
  require(w == 128 && h == 80 &&
              rgba.size() == static_cast<size_t>(w) * h * 4u,
          "Empty minimap readback dimensions mismatch (128x80)");
  require(nearRgba(sampleRgba(rgba, 128u, 80u, 64u, 40u), 0, 0, 0, 255, 0),
          "Empty minimap single-floor pixel must be clear black");
  require(ctx.validationErrorCount() == 0u,
          "MinimapRenderer empty map test generated SDL_GPU validation errors");

  minimap.shutdown();
  staging.shutdown();
  std::cout << "[PASS] MinimapRenderer empty ChunkedMap captureCleanRgba\n";
}

} // namespace

int main() {
  try {
    TestSupport::GpuTestContext ctx(true);
    GpuPipelineCache pipeline_cache;

    testDevicePropertiesAndSamplers(ctx);
    testPipelineCacheCreation(ctx, pipeline_cache);
    testRenderTargetDrawAndReadback(ctx, pipeline_cache);
    testRenderTargetZeroResizeAndRecovery(ctx);
    testStagingRingOverflowAndReset(ctx);
    testFrameContextDeferredUpload(ctx);
    testSpriteUploadStagerAndTextureArray(ctx);
    testTextureAtlasLazyGrowthAndBlit(ctx, pipeline_cache);
    testMinimapRendererEmptyMapReadback(ctx, pipeline_cache);

    pipeline_cache.shutdown();
    ctx.assertNoValidationErrors();

    std::cout << "ALL SdlGpuValidationAndLifecycleTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
