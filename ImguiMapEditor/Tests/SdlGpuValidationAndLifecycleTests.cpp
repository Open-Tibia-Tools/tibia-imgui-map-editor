#include "Tests/GpuTestContext.h"

#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Overlays/OverlayManager.h"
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
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/TextureAtlas.h"
#include "Rendering/Sprites/CreatureSpriteService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Core/Config.h"
#include "Core/HighlightSettings.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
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

class SyntheticSolidSpriteSource final : public IO::ISpriteSource {
public:
  explicit SyntheticSolidSpriteSource(uint32_t count) : count_(count) {}

  uint32_t getSpriteCount() const override { return count_; }
  uint32_t getSignature() const override { return 0x12345678u; }
  bool isTransparent() const override { return false; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32u, 32u};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t sprite_id) override {
    if (sprite_id == 0u || sprite_id > count_) {
      return std::nullopt;
    }
    IO::DecodedSprite spr;
    spr.width = 32u;
    spr.height = 32u;
    spr.rgba_data.resize(32u * 32u * 4u);
    const uint8_t r = static_cast<uint8_t>(sprite_id & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((sprite_id >> 8u) & 0xFFu);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      spr.rgba_data[i * 4u + 0u] = r;
      spr.rgba_data[i * 4u + 1u] = g;
      spr.rgba_data[i * 4u + 2u] = 99u;
      spr.rgba_data[i * 4u + 3u] = 255u;
    }
    return spr;
  }

private:
  uint32_t count_ = 0u;
};

void testUiSpriteFactoryMidFrameLruEvictionKeepsTextureAliveForDraw(
    TestSupport::GpuTestContext &ctx) {
  constexpr size_t kLimit = Services::UiSpriteFactory::kBaseTextureCacheLimit;
  constexpr size_t kOverflow = 64u;
  constexpr size_t kTotal = kLimit + kOverflow;

  ctx.clearValidationMessages();
  ctx.device().flushDeferredReleases();

  auto src = std::make_shared<SyntheticSolidSpriteSource>(
      static_cast<uint32_t>(kTotal));
  Services::UiSpriteFactory factory(src);
  factory.setGpuDevice(&ctx.device());

  std::vector<Domain::ItemType> types(kTotal);
  for (size_t i = 0; i < kTotal; ++i) {
    auto &t = types[i];
    t.server_id = static_cast<uint32_t>(100u + i);
    t.client_id = static_cast<uint32_t>(100u + i);
    t.width = 1;
    t.height = 1;
    t.layers = 1;
    t.pattern_x = 1;
    t.pattern_y = 1;
    t.pattern_z = 1;
    t.frames = 1;
    t.sprite_ids = {static_cast<uint32_t>(i + 1u)};
  }

  Rendering::Texture *first_tex = factory.getItemTexture(&types[0]);
  require(first_tex != nullptr && first_tex->isValid(),
          "Initial UiSpriteFactory texture creation failed");
  const Core::TextureHandle h0 = first_tex->textureHandle();

  // Trigger LRU eviction of early textures within the same unsubmitted frame.
  for (size_t i = 1; i < kTotal; ++i) {
    Rendering::Texture *tex = factory.getItemTexture(&types[i]);
    require(tex != nullptr && tex->isValid(),
            "UiSpriteFactory texture creation failed at index " +
                std::to_string(i));
  }

  require(factory.textureCacheSize() == kLimit,
          "UiSpriteFactory cache size must stay capped at kBaseTextureCacheLimit");
  require(ctx.device().pendingDeferredTextureCount() == kOverflow,
          "Expected exactly " + std::to_string(kOverflow) +
              " deferred texture releases, got " +
              std::to_string(ctx.device().pendingDeferredTextureCount()));

  // Read back the evicted handle before advancing frames: it must still be a
  // live SDL_GPUTexture* with intact RGBA contents and zero validation errors.
  auto *raw_h0 =
      reinterpret_cast<SDL_GPUTexture *>(static_cast<uintptr_t>(h0.raw));
  std::vector<uint8_t> rgba;
  require(GpuReadback::downloadTextureRgba(ctx.device(), raw_h0, 32u, 32u, rgba),
          "Evicted UiSpriteFactory texture must remain readable within the same frame");
  require(nearRgba(sampleRgba(rgba, 32u, 32u, 16u, 16u), 1, 0, 99, 255, 0),
          "Evicted UiSpriteFactory texture pixel mismatch");
  require(ctx.validationErrorCount() == 0u,
          "Mid-frame LRU eviction generated SDL_GPU validation errors");

  // Advancing frames 1 and 2 must keep evicted textures alive; advance 3 drains the ring.
  ctx.device().advanceFrameAndCollectDeferred();
  require(ctx.device().pendingDeferredTextureCount() == kOverflow,
          "Deferred texture ring must still retain evicted textures after 1 frame advance");
  ctx.device().advanceFrameAndCollectDeferred();
  require(ctx.device().pendingDeferredTextureCount() == kOverflow,
          "Deferred texture ring must still retain evicted textures after 2 frame advances");
  ctx.device().advanceFrameAndCollectDeferred();
  require(ctx.device().pendingDeferredTextureCount() == 0u,
          "Deferred texture ring must be empty after 3 frame advances");

  factory.setGpuDevice(nullptr);
  ctx.device().flushDeferredReleases();

  // Verify OverlaySpriteCache LRU eviction (2048 + 4) and device-detach retirement.
  {
    Rendering::OverlaySpriteCache overlay_cache(src, &ctx.device());
    for (size_t i = 0; i < 2052u; ++i) {
      require(overlay_cache.tryGetTexture(static_cast<uint32_t>(i + 1u)) != nullptr,
              "OverlaySpriteCache::tryGetTexture failed");
    }
    require(ctx.device().pendingDeferredTextureCount() == 4u,
            "OverlaySpriteCache LRU eviction must defer 4 textures");
    for (size_t i = 0; i < GpuDevice::kDeferredRingSlots; ++i) {
      ctx.device().advanceFrameAndCollectDeferred();
    }
    require(ctx.device().pendingDeferredTextureCount() == 0u,
            "OverlaySpriteCache evicted textures must drain after 3 frame advances");
    (void)overlay_cache.getTextureOrPlaceholder(0u);
    overlay_cache.setGpuDevice(nullptr);
    require(ctx.device().pendingDeferredTextureCount() == 2049u,
            "OverlaySpriteCache::setGpuDevice(nullptr) must defer all 2048 cached textures plus placeholder");
    ctx.device().flushDeferredReleases();
  }

  // Verify CreatureSpriteService LRU eviction (2048 + 4) and clearCache() retirement.
  {
    Rendering::AtlasManager creature_atlas;
    Services::CreatureSpriteService creature_svc(src, creature_atlas);
    creature_svc.setGpuDevice(&ctx.device());
    for (size_t i = 0; i < 2052u; ++i) {
      require(creature_svc.getColorizedOutfitSprite(
                  1u, 2u, static_cast<uint8_t>(i % 133u),
                  static_cast<uint8_t>((i / 133u) % 133u), 0u, 0u) != nullptr,
              "CreatureSpriteService::getColorizedOutfitSprite failed");
    }
    require(ctx.device().pendingDeferredTextureCount() == 4u,
            "CreatureSpriteService LRU eviction must defer 4 textures");
    creature_svc.clearCache();
    require(ctx.device().pendingDeferredTextureCount() == 2052u,
            "CreatureSpriteService::clearCache() must defer remaining 2048 textures");
    creature_svc.setGpuDevice(nullptr);
    ctx.device().flushDeferredReleases();
  }
  std::cout << "[PASS] UiSpriteFactory mid-frame LRU eviction defers GPU "
               "texture release across 3 frames\n";
}

void testUiSpriteFactoryBatchedFrameUploadsAndBudget(
    TestSupport::GpuTestContext &ctx) {
  constexpr size_t kAnimItems = 60u;
  constexpr size_t kAnimOutfits = 50u;
  constexpr size_t kMaxAnim = Services::UiSpriteFactory::kMaxAnimatedUploadsPerFrame;
  constexpr size_t kMaxTotal = Services::UiSpriteFactory::kMaxTotalUploadsPerFrame;
  constexpr uint32_t kTotalSprites =
      static_cast<uint32_t>((kAnimItems + kAnimOutfits) * 2u);

  static_assert(Services::UiSpriteFactory::kMaxTextureCacheLimit == 8192u,
                "Expected kMaxTextureCacheLimit == 8192u");
  static_assert(kMaxAnim == 32u, "Expected kMaxAnimatedUploadsPerFrame == 32u");
  static_assert(kMaxTotal == 96u, "Expected kMaxTotalUploadsPerFrame == 96u");

  ctx.clearValidationMessages();
  ctx.device().flushDeferredReleases();

  auto src = std::make_shared<SyntheticSolidSpriteSource>(kTotalSprites);
  Services::UiSpriteFactory factory(src);
  factory.setGpuDevice(&ctx.device());

  std::vector<Domain::ItemType> items(kAnimItems);
  for (size_t i = 0; i < kAnimItems; ++i) {
    auto &t = items[i];
    t.server_id = static_cast<uint32_t>(100u + i);
    t.client_id = static_cast<uint32_t>(100u + i);
    t.width = 1;
    t.height = 1;
    t.layers = 1;
    t.pattern_x = 1;
    t.pattern_y = 1;
    t.pattern_z = 1;
    t.frames = 2;
    const uint32_t s0 = static_cast<uint32_t>(1u + i * 2u);
    t.sprite_ids = {s0, s0 + 1u};
  }

  std::vector<IO::DatItemFragment> outfits(kAnimOutfits);
  std::vector<Domain::Outfit> look_outfits(kAnimOutfits);
  for (size_t j = 0; j < kAnimOutfits; ++j) {
    auto &o = outfits[j];
    o.id = static_cast<uint32_t>(200u + j);
    o.width = 1;
    o.height = 1;
    o.layers = 1;
    o.pattern_x = 1;
    o.pattern_y = 1;
    o.pattern_z = 1;
    o.frames = 2;
    o.has_frame_groups = false;
    const uint32_t s0 = static_cast<uint32_t>(1u + kAnimItems * 2u + j * 2u);
    o.sprite_ids = {s0, s0 + 1u};
    look_outfits[j].lookType = static_cast<uint16_t>(o.id);
  }

  auto flushFrame = [&]() {
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed for batched UI uploads");
    ctx.device().flushFrameTextureUploads(cp);
    SDL_EndGPUCopyPass(cp);
    require(!ctx.device().isFrameTextureUploadsOpen(),
            "flushFrameTextureUploads must close frame upload batch");
    require(!ctx.device().hasPendingFrameTextureUploads(),
            "hasPendingFrameTextureUploads must be false after flush");
    ctx.submitAndWait(cmd);
    ctx.device().endFrameTextureUploads();
  };

  auto checkSpritePixel = [&](Rendering::Texture *tex, uint32_t sprite_id,
                              const std::string &label) {
    require(tex != nullptr && tex->isValid(), label + " texture must be valid");
    auto *raw_tex = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(tex->textureHandle().raw));
    std::vector<uint8_t> rgba;
    require(GpuReadback::downloadTextureRgba(ctx.device(), raw_tex, 32u, 32u,
                                             rgba),
            label + " GpuReadback failed");
    const uint8_t r = static_cast<uint8_t>(sprite_id & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((sprite_id >> 8u) & 0xFFu);
    require(nearRgba(sampleRgba(rgba, 32u, 32u, 16u, 16u), r, g, 99u, 255u, 0),
            label + " RGBA mismatch for sprite " + std::to_string(sprite_id));
  };

  // Frame 1: request all 110 animated items/outfits inside a batched upload frame.
  require(ctx.device().beginFrameTextureUploads(),
          "beginFrameTextureUploads failed for frame 1");
  require(ctx.device().isFrameTextureUploadsOpen(),
          "isFrameTextureUploadsOpen must be true after begin");

  std::vector<Rendering::Texture *> item_tex(kAnimItems, nullptr);
  std::vector<Rendering::Texture *> outfit_tex(kAnimOutfits, nullptr);
  for (size_t i = 0; i < kAnimItems; ++i) {
    item_tex[i] = factory.getItemTexture(&items[i], std::nullopt, 1);
  }
  for (size_t j = 0; j < kAnimOutfits; ++j) {
    outfit_tex[j] =
        factory.getOutfitTexture(&outfits[j], look_outfits[j], 0, 1, false);
  }

  require(ctx.device().hasPendingFrameTextureUploads(),
          "Expected staged UI texture uploads after 110 animated requests");
  require(factory.textureCacheSize() == kMaxTotal,
          "Frame 1 must cap total new uploads at kMaxTotalUploadsPerFrame (96)");
  for (size_t i = 0; i < kAnimItems; ++i) {
    require(item_tex[i] != nullptr,
            "Frame 1 item request must return animated or frame-0 fallback");
  }
  for (size_t j = 0; j < 36u; ++j) {
    require(outfit_tex[j] != nullptr,
            "Frame 1 outfits 0..35 must return frame-0 fallback");
  }
  for (size_t j = 36u; j < kAnimOutfits; ++j) {
    require(outfit_tex[j] == nullptr,
            "Frame 1 outfits 36..49 must defer once 96 total uploads are reached");
  }

  // Destroying a staged Texture mid-frame must defer release rather than UAF.
  const size_t deferred_before = ctx.device().pendingDeferredTextureCount();
  {
    std::array<uint8_t, 4u * 4u * 4u> tmp_rgba{};
    tmp_rgba.fill(255u);
    Rendering::Texture temp_tex(ctx.device(), 4u, 4u, tmp_rgba.data());
    require(temp_tex.isValid(), "Temporary mid-frame Texture creation failed");
  }
  require(ctx.device().pendingDeferredTextureCount() == deferred_before + 1u,
          "Mid-frame Texture destruction must defer release while uploads are open");

  flushFrame();
  // First 32 items received frame 1; items 32..59 and outfits 0..35 fell back to frame 0.
  checkSpritePixel(item_tex[0], items[0].sprite_ids[1], "item[0] f1");
  checkSpritePixel(item_tex[31], items[31].sprite_ids[1], "item[31] f1");
  checkSpritePixel(item_tex[32], items[32].sprite_ids[0], "item[32] f0 fallback");
  checkSpritePixel(outfit_tex[0], outfits[0].sprite_ids[0],
                   "outfit[0] f0 fallback");
  require(ctx.validationErrorCount() == 0u,
          "Frame 1 batched UI uploads generated SDL_GPU validation errors");

  // Frames 2..4: progressively upload remaining animated frames until 100% cached.
  // Frame 2: 28 items f1 + 4 outfits f1 + 14 outfits f0 => 96 + 46 = 142
  // Frame 3: 32 outfits f1 => 174
  // Frame 4: 14 outfits f1 => 188
  constexpr std::array<size_t, 3> kExpectedCacheSizes = {142u, 174u, 188u};
  for (size_t step = 0; step < kExpectedCacheSizes.size(); ++step) {
    ctx.device().advanceFrameAndCollectDeferred();
    require(ctx.device().beginFrameTextureUploads(),
            "beginFrameTextureUploads failed on frame " +
                std::to_string(step + 2u));
    for (size_t i = 0; i < kAnimItems; ++i) {
      item_tex[i] = factory.getItemTexture(&items[i], std::nullopt, 1);
      require(item_tex[i] != nullptr, "Item texture missing on progressive frame");
    }
    for (size_t j = 0; j < kAnimOutfits; ++j) {
      outfit_tex[j] =
          factory.getOutfitTexture(&outfits[j], look_outfits[j], 0, 1, false);
      require(outfit_tex[j] != nullptr,
              "Outfit texture missing on progressive frame");
    }
    require(factory.textureCacheSize() == kExpectedCacheSizes[step],
            "Unexpected cache size after progressive frame " +
                std::to_string(step + 2u) + ": got " +
                std::to_string(factory.textureCacheSize()));
    flushFrame();
  }

  require(ctx.device().pendingDeferredTextureCount() == 0u,
          "Mid-frame temporary Texture release must drain after 3 frame advances");
  checkSpritePixel(item_tex[59], items[59].sprite_ids[1], "item[59] f1");
  checkSpritePixel(outfit_tex[49], outfits[49].sprite_ids[1], "outfit[49] f1");

  // Frame 5: all 110 animated entries must hit cache with zero pending uploads.
  ctx.device().advanceFrameAndCollectDeferred();
  require(ctx.device().beginFrameTextureUploads(),
          "beginFrameTextureUploads failed for cache-hit frame 5");
  for (size_t i = 0; i < kAnimItems; ++i) {
    require(factory.getItemTexture(&items[i], std::nullopt, 1) == item_tex[i],
            "Expected cached item frame-1 pointer");
  }
  for (size_t j = 0; j < kAnimOutfits; ++j) {
    require(factory.getOutfitTexture(&outfits[j], look_outfits[j], 0, 1,
                                     false) == outfit_tex[j],
            "Expected cached outfit frame-1 pointer");
  }
  require(!ctx.device().hasPendingFrameTextureUploads(),
          "100% cached animated requests must enqueue zero uploads");
  ctx.device().endFrameTextureUploads();

  // Verify BrushPreviewResolver omits fallbackLabel on valid non-null textures.
  struct ClientSpriteStubBrush final : public Brushes::IBrush {
    std::string name = "StubSprite";
    const std::string &getName() const override { return name; }
    Brushes::BrushType getType() const override {
      return Brushes::BrushType::Raw;
    }
    uint32_t getLookId() const override { return 0u; }
    Brushes::BrushPreviewDescriptor getPreviewDescriptor() const override {
      return {.kind = Brushes::BrushPreviewKind::ClientSprite, .numericId = 1u};
    }
    bool draw(Domain::ChunkedMap &, Domain::Tile *,
              const Brushes::DrawContext &) override {
      return false;
    }
    bool undraw(Domain::ChunkedMap &, Domain::Tile *) override { return false; }
  };
  Services::SpriteManager sprite_mgr(src, false);
  sprite_mgr.setGpuDevice(&ctx.device());
  Services::ClientDataService client_data;
  client_data.getMutableItemDefinitionStore().setItems({items[0]});
  client_data.registerOutfitData(outfits[0]);
  Brushes::RawBrush raw_brush(static_cast<uint16_t>(items[0].server_id),
                              client_data.getItemTypeByServerId(items[0].server_id));
  Brushes::CreatureBrush creature_brush("PreviewCreature", look_outfits[0], false);
  ClientSpriteStubBrush client_sprite_brush;

  require(ctx.device().beginFrameTextureUploads(),
          "beginFrameTextureUploads failed for BrushPreviewResolver check");
  const auto raw_prev =
      UI::Utils::ResolveBrushPreview(&raw_brush, &client_data, &sprite_mgr);
  const auto creature_prev = UI::Utils::ResolveBrushPreview(
      &creature_brush, &client_data, &sprite_mgr);
  const auto sprite_prev = UI::Utils::ResolveBrushPreview(
      &client_sprite_brush, &client_data, &sprite_mgr);
  const auto pre_resolved_creature = UI::Utils::GetCreaturePreview(
      client_data, sprite_mgr, look_outfits[0],
      {.outfit_already_resolved = true});
  flushFrame();

  require(raw_prev.region.isValid() && raw_prev.fallbackLabel.empty(),
          "Valid RawBrush preview must leave fallbackLabel empty");
  require(creature_prev.region.isValid() &&
              creature_prev.fallbackLabel.empty(),
          "Valid CreatureBrush preview must leave fallbackLabel empty");
  require(sprite_prev.region.isValid() && sprite_prev.fallbackLabel.empty(),
          "Valid ClientSprite preview must leave fallbackLabel empty");
  require(pre_resolved_creature.region.isValid(),
          "GetCreaturePreview with outfit_already_resolved must succeed");

  sprite_mgr.shutdownGpu();
  factory.setGpuDevice(nullptr);
  ctx.device().flushDeferredReleases();
  require(ctx.validationErrorCount() == 0u,
          "Batched UI upload & budget test generated SDL_GPU validation errors");

  std::cout << "[PASS] UiSpriteFactory batched uploads, 32/96 frame budget, "
               "safe mid-frame Texture reset, and valid fallbackLabel elision\n";
}

class SizedSolidSpriteSource final : public IO::ISpriteSource {
public:
  struct Spec {
    uint16_t width = 32u;
    uint16_t height = 32u;
    std::array<uint8_t, 4> rgba{255u, 0u, 0u, 255u};
  };

  void addSpec(uint32_t sprite_id, Spec spec) {
    if (sprite_id == 0u) {
      return;
    }
    if (specs_.size() <= sprite_id) {
      specs_.resize(static_cast<size_t>(sprite_id) + 1u);
    }
    specs_[sprite_id] = spec;
    if (sprite_id > count_) {
      count_ = sprite_id;
    }
  }

  void setDecodeDelay(std::chrono::microseconds delay) noexcept {
    decode_delay_ = delay;
  }
  void setAsyncMode(IO::AsyncPreviewDecodeMode mode) noexcept {
    async_mode_ = mode;
  }
  uint32_t decodeCalls() const noexcept {
    return decode_calls_.load(std::memory_order_relaxed);
  }

  IO::AsyncPreviewDecodeMode asyncPreviewDecodeMode() const noexcept override {
    return async_mode_;
  }
  uint32_t getSpriteCount() const override { return count_; }
  uint32_t getSignature() const override { return 0xA71A5202u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    if (sprite_id == 0u || sprite_id >= specs_.size()) {
      return {32u, 32u};
    }
    return {specs_[sprite_id].width, specs_[sprite_id].height};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    if (sprite_id == 0u || sprite_id >= specs_.size()) {
      return std::nullopt;
    }
    decode_calls_.fetch_add(1u, std::memory_order_relaxed);
    if (decode_delay_.count() > 0) {
      std::this_thread::sleep_for(decode_delay_);
    }
    const Spec &spec = specs_[sprite_id];
    IO::DecodedSprite spr;
    spr.width = spec.width;
    spr.height = spec.height;
    const size_t px_count =
        static_cast<size_t>(spec.width) * static_cast<size_t>(spec.height);
    spr.rgba_data.resize(px_count * 4u);
    for (size_t i = 0; i < px_count; ++i) {
      spr.rgba_data[i * 4u + 0u] = spec.rgba[0];
      spr.rgba_data[i * 4u + 1u] = spec.rgba[1];
      spr.rgba_data[i * 4u + 2u] = spec.rgba[2];
      spr.rgba_data[i * 4u + 3u] = spec.rgba[3];
    }
    return spr;
  }

private:
  std::vector<Spec> specs_;
  uint32_t count_ = 0u;
  IO::AsyncPreviewDecodeMode async_mode_ =
      IO::AsyncPreviewDecodeMode::SynchronousOnly;
  std::chrono::microseconds decode_delay_{0};
  std::atomic<uint32_t> decode_calls_{0u};
};

void testUiSpriteAtlasSubregionGutterClearCacheAndAsyncWorkers(
    TestSupport::GpuTestContext &ctx) {
  constexpr uint32_t kPageDim = Rendering::UiSpriteAtlas::kPageDimension;
  static_assert(kPageDim == 2048u, "Expected 2048x2048 UI sprite atlas page");

  auto makeItem = [](uint32_t sid, uint32_t sprite_id) {
    Domain::ItemType t;
    t.server_id = sid;
    t.client_id = sid;
    t.width = 1;
    t.height = 1;
    t.layers = 1;
    t.pattern_x = 1;
    t.pattern_y = 1;
    t.pattern_z = 1;
    t.frames = 1;
    t.sprite_ids = {sprite_id};
    return t;
  };
  auto makeOutfit = [](uint32_t oid, uint32_t sprite_id) {
    IO::DatItemFragment o;
    o.id = oid;
    o.width = 1;
    o.height = 1;
    o.layers = 1;
    o.pattern_x = 1;
    o.pattern_y = 1;
    o.pattern_z = 1;
    o.frames = 1;
    o.has_frame_groups = false;
    o.sprite_ids = {sprite_id};
    return o;
  };
  auto flushAtlasUploads = [&]() {
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    if (ctx.device().hasPendingFrameTextureUploads()) {
      SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
      require(cp != nullptr, "SDL_BeginGPUCopyPass failed for UiSpriteAtlas");
      ctx.device().flushFrameTextureUploads(cp);
      SDL_EndGPUCopyPass(cp);
    }
    ctx.submitAndWait(cmd);
    ctx.device().endFrameTextureUploads();
  };
  auto verifyRegionAndGutter = [&](const std::vector<uint8_t> &page_rgba,
                                   const Core::UiTextureRegion &reg,
                                   uint16_t exp_w, uint16_t exp_h,
                                   const std::array<uint8_t, 4> &exp_px,
                                   const std::string &label) {
    require(reg.isValid(), label + " region must be valid");
    require(reg.width == exp_w && reg.height == exp_h,
            label + " region dimensions mismatch");
    const uint32_t x0 = static_cast<uint32_t>(std::lround(reg.u0 * kPageDim));
    const uint32_t y0 = static_cast<uint32_t>(std::lround(reg.v0 * kPageDim));
    const uint32_t x1 = static_cast<uint32_t>(std::lround(reg.u1 * kPageDim));
    const uint32_t y1 = static_cast<uint32_t>(std::lround(reg.v1 * kPageDim));
    require(x1 - x0 == exp_w && y1 - y0 == exp_h,
            label + " UV sub-rect pixel span mismatch");
    require(x0 >= 1u && y0 >= 1u && x1 < kPageDim && y1 < kPageDim,
            label + " missing 1px gutter margin inside atlas page");

    const std::array<std::pair<uint32_t, uint32_t>, 5> inner_pts = {{
        {x0, y0},
        {x1 - 1u, y0},
        {x0, y1 - 1u},
        {x1 - 1u, y1 - 1u},
        {x0 + exp_w / 2u, y0 + exp_h / 2u},
    }};
    for (const auto [px, py] : inner_pts) {
      require(nearRgba(sampleRgba(page_rgba, kPageDim, kPageDim, px, py),
                       exp_px[0], exp_px[1], exp_px[2], exp_px[3], 0),
              label + " interior RGBA mismatch");
    }

    for (uint32_t x = x0 - 1u; x <= x1; ++x) {
      require(nearRgba(sampleRgba(page_rgba, kPageDim, kPageDim, x, y0 - 1u),
                       0u, 0u, 0u, 0u, 0),
              label + " top gutter pixel must be 0,0,0,0");
      require(nearRgba(sampleRgba(page_rgba, kPageDim, kPageDim, x, y1), 0u, 0u,
                       0u, 0u, 0),
              label + " bottom gutter pixel must be 0,0,0,0");
    }
    for (uint32_t y = y0; y < y1; ++y) {
      require(nearRgba(sampleRgba(page_rgba, kPageDim, kPageDim, x0 - 1u, y),
                       0u, 0u, 0u, 0u, 0),
              label + " left gutter pixel must be 0,0,0,0");
      require(nearRgba(sampleRgba(page_rgba, kPageDim, kPageDim, x1, y), 0u, 0u,
                       0u, 0u, 0),
              label + " right gutter pixel must be 0,0,0,0");
    }
    return std::pair<uint32_t, uint32_t>{x0, y0};
  };

  ctx.clearValidationMessages();
  ctx.device().flushDeferredReleases();

  // (a) Pack distinct 32x32 and 64x64 item & outfit sprites onto 1 shared page.
  {
    auto src = std::make_shared<SizedSolidSpriteSource>();
    constexpr std::array<SizedSolidSpriteSource::Spec, 7> kSpecs = {{
        {32u, 32u, {210u, 40u, 30u, 255u}},   // id 1: item 32x32
        {32u, 32u, {30u, 190u, 60u, 255u}},   // id 2: item 32x32
        {64u, 64u, {40u, 80u, 230u, 255u}},   // id 3: item 64x64
        {32u, 32u, {220u, 180u, 20u, 255u}},  // id 4: outfit 32x32
        {64u, 64u, {180u, 40u, 220u, 255u}},  // id 5: outfit 64x64
        {32u, 32u, {15u, 220u, 200u, 255u}},  // id 6: post-clear reuse 32x32
        {64u, 64u, {250u, 120u, 10u, 255u}},  // id 7: post-clear reuse 64x64
    }};
    for (size_t i = 0; i < kSpecs.size(); ++i) {
      src->addSpec(static_cast<uint32_t>(i + 1u), kSpecs[i]);
    }

    Services::UiSpriteFactory factory(src);
    factory.setGpuDevice(&ctx.device());

    const auto item1 = makeItem(100u, 1u);
    const auto item2 = makeItem(101u, 2u);
    const auto item3 = makeItem(102u, 3u);
    const auto outfit4 = makeOutfit(200u, 4u);
    const auto outfit5 = makeOutfit(201u, 5u);
    Domain::Outfit look4{.lookType = 200u};
    Domain::Outfit look5{.lookType = 201u};

    require(ctx.device().beginFrameTextureUploads(),
            "beginFrameTextureUploads failed for UiSpriteAtlas packing");
    const auto r1 = factory.getItemRegion(&item1);
    const auto r2 = factory.getItemRegion(&item2);
    const auto r3 = factory.getItemRegion(&item3);
    const auto r4 = factory.getOutfitRegion(&outfit4, look4, 0, 0, false);
    const auto r5 = factory.getOutfitRegion(&outfit5, look5, 0, 0, false);
    flushAtlasUploads();

    require(factory.atlasPageCount() == 1u,
            "Distinct 32x32 and 64x64 previews must share 1 atlas page");
    require(factory.atlasRegionCount() == 5u,
            "Expected 5 packed regions on UiSpriteAtlas");
    require(r1.texture == r2.texture && r1.texture == r3.texture &&
                r1.texture == r4.texture && r1.texture == r5.texture,
            "All packed item/outfit regions must share the same SDL_GPUTexture");

    auto *raw_page = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(r1.texture.raw));
    std::vector<uint8_t> page_rgba;
    require(GpuReadback::downloadTextureRgba(ctx.device(), raw_page, kPageDim,
                                             kPageDim, page_rgba),
            "GpuReadback failed for 2048x2048 UiSpriteAtlas page");
    const auto p1 = verifyRegionAndGutter(page_rgba, r1, 32u, 32u,
                                          kSpecs[0].rgba, "item1 32x32");
    const auto p2 = verifyRegionAndGutter(page_rgba, r2, 32u, 32u,
                                          kSpecs[1].rgba, "item2 32x32");
    const auto p3 = verifyRegionAndGutter(page_rgba, r3, 64u, 64u,
                                          kSpecs[2].rgba, "item3 64x64");
    const auto p4 = verifyRegionAndGutter(page_rgba, r4, 32u, 32u,
                                          kSpecs[3].rgba, "outfit4 32x32");
    const auto p5 = verifyRegionAndGutter(page_rgba, r5, 64u, 64u,
                                          kSpecs[4].rgba, "outfit5 64x64");

    // (b) clearCache() retains the 2048x2048 page and reuses slots after 3 epochs.
    factory.clearCache();
    require(ctx.device().pendingDeferredTextureCount() == 0u,
            "UiSpriteFactory::clearCache() must not defer/destroy atlas pages");
    require(factory.atlasPageCount() == 1u,
            "UiSpriteFactory::clearCache() must retain the 2048x2048 atlas page");
    require(factory.atlasRegionCount() == 0u,
            "UiSpriteFactory::clearCache() must clear logical atlas entries");

    for (int i = 0; i < 3; ++i) {
      ctx.device().advanceFrameAndCollectDeferred();
    }

    const auto item6 = makeItem(106u, 6u);
    const auto item7 = makeItem(107u, 7u);
    require(ctx.device().beginFrameTextureUploads(),
            "beginFrameTextureUploads failed for post-clear slot reuse");
    const auto r6 = factory.getItemRegion(&item6);
    const auto r7 = factory.getItemRegion(&item7);
    flushAtlasUploads();

    require(factory.atlasPageCount() == 1u && factory.atlasRegionCount() == 2u,
            "Post-clear uploads must stay on the single retained atlas page");
    require(r6.texture == r1.texture && r7.texture == r1.texture,
            "Post-clear regions must reuse the retained page handle");
    require(GpuReadback::downloadTextureRgba(ctx.device(), raw_page, kPageDim,
                                             kPageDim, page_rgba),
            "GpuReadback failed for post-clear UiSpriteAtlas page");
    const auto p6 = verifyRegionAndGutter(page_rgba, r6, 32u, 32u,
                                          kSpecs[5].rgba, "item6 reused 32x32");
    const auto p7 = verifyRegionAndGutter(page_rgba, r7, 64u, 64u,
                                          kSpecs[6].rgba, "item7 reused 64x64");
    require(p6 == p1 || p6 == p2 || p6 == p4,
            "Post-clear 32x32 region must reuse a freed 32x32 slot");
    require(p7 == p3 || p7 == p5,
            "Post-clear 64x64 region must reuse a freed 64x64 slot");

    factory.setGpuDevice(nullptr);
    ctx.device().flushDeferredReleases();
  }

  // (c) SharedSourceWorkers async decode, drainCompleted, and clearCache cancellation.
  {
    constexpr size_t kAsyncCount = 16u;
    constexpr size_t kCancelCount = 32u;
    constexpr uint32_t kProbeId = 60u;
    auto src = std::make_shared<SizedSolidSpriteSource>();
    src->setAsyncMode(IO::AsyncPreviewDecodeMode::SharedSourceWorkers);
    src->setDecodeDelay(std::chrono::milliseconds(1));
    for (uint32_t id = 1u; id <= kProbeId; ++id) {
      src->addSpec(id, {32u, 32u,
                        {static_cast<uint8_t>(id * 7u),
                         static_cast<uint8_t>(id * 13u), 180u, 255u}});
    }

    Services::UiSpriteFactory factory(src);
    factory.setGpuDevice(&ctx.device());

    std::vector<Domain::ItemType> async_items;
    async_items.reserve(kAsyncCount);
    for (size_t i = 0; i < kAsyncCount; ++i) {
      async_items.push_back(
          makeItem(static_cast<uint32_t>(500u + i), static_cast<uint32_t>(i + 1u)));
    }

    require(ctx.device().beginFrameTextureUploads(),
            "beginFrameTextureUploads failed for async worker enqueue");
    std::vector<Core::UiTextureRegion> regions(kAsyncCount);
    for (size_t i = 0; i < kAsyncCount; ++i) {
      regions[i] = factory.getItemRegion(&async_items[i]);
    }
    flushAtlasUploads();
    require(factory.hasAsyncWorkers(),
            "SharedSourceWorkers source exceeding sync budget must spawn async workers");

    bool all_ready = false;
    for (int poll = 0; poll < 400 && !all_ready; ++poll) {
      ctx.device().advanceFrameAndCollectDeferred();
      require(ctx.device().beginFrameTextureUploads(),
              "beginFrameTextureUploads failed while draining async workers");
      all_ready = true;
      for (size_t i = 0; i < kAsyncCount; ++i) {
        if (!regions[i].isValid()) {
          regions[i] = factory.getItemRegion(&async_items[i]);
        }
        all_ready = all_ready && regions[i].isValid();
      }
      flushAtlasUploads();
      if (!all_ready) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(all_ready,
            "All async SharedSourceWorkers previews must drain into valid atlas regions");
    require(factory.atlasPageCount() == 1u &&
                factory.atlasRegionCount() == kAsyncCount,
            "Expected all 16 async previews on 1 atlas page");
    require(src->decodeCalls() >= kAsyncCount,
            "Expected SharedSourceWorkers to decode all requested sprites");

    auto *async_page = reinterpret_cast<SDL_GPUTexture *>(
        static_cast<uintptr_t>(regions.back().texture.raw));
    std::vector<uint8_t> page_rgba;
    require(GpuReadback::downloadTextureRgba(ctx.device(), async_page, kPageDim,
                                             kPageDim, page_rgba),
            "GpuReadback failed for async UiSpriteAtlas page");
    const uint32_t last_id = static_cast<uint32_t>(kAsyncCount);
    (void)verifyRegionAndGutter(
        page_rgba, regions.back(), 32u, 32u,
        {static_cast<uint8_t>(last_id * 7u),
         static_cast<uint8_t>(last_id * 13u), 180u, 255u},
        "async last item");

    // Enqueue a batch of uncached items and cancel immediately via clearCache().
    std::vector<Domain::ItemType> cancel_items;
    cancel_items.reserve(kCancelCount);
    for (size_t i = 0; i < kCancelCount; ++i) {
      cancel_items.push_back(
          makeItem(static_cast<uint32_t>(700u + i),
                   static_cast<uint32_t>(20u + i)));
    }
    require(ctx.device().beginFrameTextureUploads(),
            "beginFrameTextureUploads failed for async cancellation batch");
    for (const auto &it : cancel_items) {
      (void)factory.getItemRegion(&it);
    }
    factory.clearCache();
    flushAtlasUploads();
    require(factory.atlasRegionCount() == 0u &&
                factory.atlasPageCount() == 1u &&
                ctx.device().pendingDeferredTextureCount() == 0u,
            "clearCache() during async decode must clear entries and keep page");

    // Wait for any in-flight worker decodes, then trigger drainCompleted via a probe item.
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    const auto probe_item = makeItem(999u, kProbeId);
    for (int f = 0; f < 3; ++f) {
      ctx.device().advanceFrameAndCollectDeferred();
      require(ctx.device().beginFrameTextureUploads(),
              "beginFrameTextureUploads failed during post-cancel drain");
      const auto probe_reg = factory.getItemRegion(&probe_item);
      flushAtlasUploads();
      require(probe_reg.isValid(), "Probe item after clearCache() must succeed");
    }
    require(factory.atlasRegionCount() == 1u,
            "Cancelled async worker results must be dropped after clearCache()");

    factory.setGpuDevice(nullptr);
    ctx.device().flushDeferredReleases();
  }

  require(ctx.validationErrorCount() == 0u,
          "UiSpriteAtlas subregion/clearCache/async test generated SDL_GPU validation errors");
  std::cout << "[PASS] UiSpriteAtlas 2048x2048 packing, 1px gutter, clearCache "
               "slot reuse, and SharedSourceWorkers async drain/cancel\n";
}

enum class OverlayTeardownMode {
  ReleaseGpuResources,
  SetNullContext,
  SwitchToSecondValidDevice,
};

void testSearchTargetPulseOverlayReleaseBeforeDeviceShutdown(
    OverlayTeardownMode mode) {
  struct ScopedImGuiContext {
    ImGuiContext *ctx = nullptr;
    ScopedImGuiContext() {
      ctx = ImGui::CreateContext();
      auto &io = ImGui::GetIO();
      io.DisplaySize = ImVec2(256.0f, 256.0f);
      unsigned char *pixels = nullptr;
      int w = 0;
      int h = 0;
      io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
      ImGui::NewFrame();
    }
    ~ScopedImGuiContext() {
      if (ctx != nullptr) {
        ImGui::EndFrame();
        ImGui::DestroyContext(ctx);
      }
    }
  } imgui_scope;

  TestSupport::GpuValidationLogCapture validation;
  GpuDevice local_device;
  const bool local_debug =
      (mode != OverlayTeardownMode::SwitchToSecondValidDevice);
  require(local_device.initialize(GpuDevice::Options{.debug_mode = local_debug}),
          "Local GpuDevice init failed");
  GpuPipelineCache local_cache;
  const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
  require(local_cache.initialize(local_device.handle(), shader_dir),
          "Local GpuPipelineCache init failed");
  GpuStagingRing local_staging;
  require(local_staging.initialize(local_device.handle()),
          "Local GpuStagingRing init failed");

  auto sprite_src = std::make_shared<SyntheticSolidSpriteSource>(4u);
  Services::SpriteManager sprite_mgr(sprite_src, false);
  sprite_mgr.setGpuDevice(&local_device);

  Services::ClientDataService client_data;
  Domain::ItemType item_type;
  item_type.server_id = 670u;
  item_type.client_id = 670u;
  item_type.width = 1;
  item_type.height = 1;
  item_type.layers = 1;
  item_type.pattern_x = 1;
  item_type.pattern_y = 1;
  item_type.pattern_z = 1;
  item_type.frames = 1;
  item_type.sprite_ids = {1u};
  client_data.getMutableItemDefinitionStore().setItems({item_type});

  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2u, 3u, 57u, "PulseTest");
  const Domain::Position pos{10, 10, 7};
  Domain::Tile *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<Domain::Item>(670u);
  item->setType(client_data.getItemTypeByServerId(670u));
  tile->addItem(std::move(item));
  const uint64_t instance_id = tile->getItems().front()->getInstanceId();
  require(instance_id != 0u,
          "Stamped tile item must have non-zero instance ID");

  Domain::Search::SearchCanvasPulseTarget pulse;
  pulse.position = pos;
  pulse.entity_instance_id = instance_id;
  pulse.item_id = 670u;
  pulse.kind = Domain::Search::SearchResultKind::GenericItem;
  pulse.epoch = 1u;
  pulse.active = true;

  UI::MapViewCamera camera;
  camera.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(256.0f, 256.0f));
  camera.setCurrentFloor(7);
  camera.setZoom(1.0f);
  camera.centerOnTile(pos);

  Services::ViewSettings view_settings;
  Core::HighlightSettings highlight;

  // Declare overlay_mgr AFTER local_device so it would crash in ~OverlayManager()
  // if SearchTargetPulseOverlay::clearCache() forgot mask_texture_.reset().
  Presentation::OverlayManager overlay_mgr;
  require(local_staging.mapBatch(true), "local_staging.mapBatch failed");
  SDL_GPUCommandBuffer *cmd =
      SDL_AcquireGPUCommandBuffer(local_device.handle());
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");
  struct ScopedCmdCancel {
    SDL_GPUCommandBuffer *cmd = nullptr;
    ~ScopedCmdCancel() {
      if (cmd != nullptr) {
        SDL_CancelGPUCommandBuffer(cmd);
      }
    }
  } cmd_guard{cmd};
  GpuFrameContext frame_ctx;
  frame_ctx.beginFrame(local_device.handle(), cmd, &local_staging);

  ImDrawList draw_list(ImGui::GetDrawListSharedData());
  draw_list._ResetForNewFrame();
  draw_list.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(256.0f, 256.0f), false);

  overlay_mgr.setGpuContext(&local_device, &local_cache, &local_staging,
                            &frame_ctx);
  // Begin the per-frame silhouette queue just like MapPanel does.
  overlay_mgr.renderSelectionOverlays(UI::SelectionOverlayRequest{
      .drawList = &draw_list,
      .camera = &camera,
      .showGrid = false,
  });
  overlay_mgr.renderWorldOverlays(UI::WorldOverlayRequest{
      .drawList = &draw_list,
      .camera = &camera,
      .map = &map,
      .clientData = &client_data,
      .spriteManager = &sprite_mgr,
      .viewSettings = &view_settings,
      .searchPulseTarget = &pulse,
      .highlightSettings = &highlight,
  });

  bool saw_silhouette_callback = false;
  for (const ImDrawCmd &draw_cmd : draw_list.CmdBuffer) {
    if (draw_cmd.UserCallback != nullptr) {
      saw_silhouette_callback = true;
      break;
    }
  }
  require(saw_silhouette_callback,
          "Expected SearchTargetPulseOverlay to emit silhouette GPU callback");

  require(frame_ctx.flushPendingOverlayUploads(),
          "flushPendingOverlayUploads failed for SearchTargetPulseOverlay");
  frame_ctx.endFrame();
  local_staging.unmapAll();
  cmd_guard.cmd = nullptr;
  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");
  require(local_device.waitForIdle(), "local_device.waitForIdle failed");

  // Shut down GPU resources while overlay_mgr remains alive past
  // local_device.shutdown(), verifying releaseGpuResources(),
  // setGpuContext(nullptr, ...), and valid->valid context switching independently.
  if (mode == OverlayTeardownMode::SwitchToSecondValidDevice) {
    GpuDevice second_device;
    require(second_device.initialize(GpuDevice::Options{.debug_mode = true}),
            "Second GpuDevice init failed");
    GpuPipelineCache second_cache;
    require(second_cache.initialize(second_device.handle(), shader_dir),
            "Second GpuPipelineCache init failed");
    GpuStagingRing second_staging;
    require(second_staging.initialize(second_device.handle()),
            "Second GpuStagingRing init failed");

    overlay_mgr.setGpuContext(&second_device, &second_cache, &second_staging,
                              nullptr);
    sprite_mgr.shutdownGpu();
    local_staging.shutdown();
    local_cache.shutdown();
    local_device.shutdown();

    overlay_mgr.releaseGpuResources();
    second_staging.shutdown();
    second_cache.shutdown();
    second_device.shutdown();
    validation.assertNoValidationErrors();

    std::cout << "[PASS] SearchTargetPulseOverlay releases mask texture before "
                 "GpuDevice shutdown (valid->valid switch)\n";
    return;
  }

  if (mode == OverlayTeardownMode::SetNullContext) {
    overlay_mgr.setGpuContext(nullptr, nullptr, nullptr, nullptr);
  } else {
    overlay_mgr.releaseGpuResources();
  }
  sprite_mgr.shutdownGpu();
  local_staging.shutdown();
  local_cache.shutdown();
  local_device.shutdown();
  validation.assertNoValidationErrors();

  std::cout << "[PASS] SearchTargetPulseOverlay releases mask texture before "
               "GpuDevice shutdown ("
            << (mode == OverlayTeardownMode::SetNullContext
                    ? "setGpuContext(nullptr)"
                    : "releaseGpuResources()")
            << ")\n";
}

void testRenderingManagerMultiSessionReleaseWithInFlightSubmission() {
  TestSupport::GpuValidationLogCapture validation;
  RenderingManager rm;
  rm.setShaderDirectory(Services::StoragePaths{}.findBundledShadersDir());
  require(rm.initializeGpu(nullptr, GpuDevice::Options{.debug_mode = true}),
          "RenderingManager::initializeGpu failed");

  auto sprite_src = std::make_shared<SyntheticSolidSpriteSource>(4u);
  Services::SpriteManager sprite_mgr(sprite_src, false);
  Services::ClientDataService client_data;
  Domain::ItemType ground_type;
  ground_type.server_id = 100u;
  ground_type.client_id = 100u;
  ground_type.group = Domain::ItemGroup::Ground;
  ground_type.width = 1;
  ground_type.height = 1;
  ground_type.layers = 1;
  ground_type.pattern_x = 1;
  ground_type.pattern_y = 1;
  ground_type.pattern_z = 1;
  ground_type.frames = 1;
  ground_type.minimap_color = 24u;
  ground_type.sprite_ids = {1u};
  client_data.getMutableItemDefinitionStore().setItems({ground_type});

  rm.setRenderer(rm.createRenderer(&client_data, &sprite_mgr), &sprite_mgr);
  require(rm.getRenderer() != nullptr, "RenderingManager::createRenderer failed");

  AppLogic::MapTabManager tab_mgr;
  tab_mgr.setClientData(&client_data);
  tab_mgr.setRenderingManager(&rm);

  auto map1 = std::make_unique<Domain::ChunkedMap>();
  map1->createNew(64, 64, 1098, 2u, 3u, 57u, "Map1");
  map1->getOrCreateTile(Domain::Position{10, 10, 7})
      ->setGround(std::make_unique<Domain::Item>(100u));
  auto map2 = std::make_unique<Domain::ChunkedMap>();
  map2->createNew(64, 64, 1098, 2u, 3u, 57u, "Map2");
  map2->getOrCreateTile(Domain::Position{12, 12, 7})
      ->setGround(std::make_unique<Domain::Item>(100u));

  const int tab1 = tab_mgr.openMap(std::move(map1));
  const int tab2 = tab_mgr.openMap(std::move(map2));
  auto *s1 = tab_mgr.getSession(tab1);
  auto *s2 = tab_mgr.getSession(tab2);
  require(s1 != nullptr && s2 != nullptr, "MapTabManager::openMap failed");
  auto *rs1 = rm.getRenderState(s1->getID());
  auto *rs2 = rm.getRenderState(s2->getID());
  require(rs1 != nullptr && rs2 != nullptr, "RenderState missing for tab");

  MinimapRenderer minimap;
  require(minimap.initialize(*rm.getGpuDevice(), *rm.getPipelineCache(),
                             *rm.getStagingRing()),
          "MinimapRenderer::initialize failed");

  // Submit GPU work (both MapRenderer and MinimapRenderer) without manual waitForIdle()
  // before SessionLifecycleManager tears down both sessions. Use separate targets
  // matching each renderer's D3D12 clear-color hint.
  GpuRenderTarget map_target(rm.getGpuDevice()->handle());
  map_target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                               Config::Rendering::VIEWPORT_CLEAR.g,
                               Config::Rendering::VIEWPORT_CLEAR.b,
                               Config::Rendering::VIEWPORT_CLEAR.a);
  require(map_target.resize(96, 64), "map_target.resize failed");
  GpuRenderTarget minimap_target(rm.getGpuDevice()->handle());
  minimap_target.setClearColorHint(0.0f, 0.0f, 0.0f, 1.0f);
  require(minimap_target.resize(96, 64), "minimap_target.resize failed");
  require(rm.getStagingRing()->mapBatch(true), "staging mapBatch failed");
  SDL_GPUCommandBuffer *cmd =
      SDL_AcquireGPUCommandBuffer(rm.getGpuDevice()->handle());
  require(cmd != nullptr, "SDL_AcquireGPUCommandBuffer failed");
  GpuFrameContext frame_ctx;
  frame_ctx.beginFrame(rm.getGpuDevice()->handle(), cmd, rm.getStagingRing());
  rm.getRenderer()->setCameraPosition(10.0f, 10.0f);
  rm.getRenderer()->setFloor(7);
  rm.getRenderer()->renderToTarget(frame_ctx, map_target, *s1->getMap(), *rs1,
                                   96, 64, AnimationTicks{});
  rm.getRenderer()->setCameraPosition(12.0f, 12.0f);
  rm.getRenderer()->renderToTarget(frame_ctx, map_target, *s2->getMap(), *rs2,
                                   96, 64, AnimationTicks{});
  require(minimap.renderViewTo(frame_ctx, minimap_target, 96, 64,
                               MinimapRenderer::RenderViewParams{
                                   .map = s1->getMap(),
                                   .client_data = &client_data,
                                   .center_x = 10.0,
                                   .center_y = 10.0,
                                   .floor = 7,
                                   .zoom_step = MinimapRenderer::DEFAULT_ZOOM_STEP,
                               }),
          "minimap.renderViewTo(map1 fine) failed");
  require(minimap.renderViewTo(frame_ctx, minimap_target, 96, 64,
                               MinimapRenderer::RenderViewParams{
                                   .map = s1->getMap(),
                                   .client_data = &client_data,
                                   .center_x = 10.0,
                                   .center_y = 10.0,
                                   .floor = 7,
                                   .zoom_step = 2,
                               }),
          "minimap.renderViewTo(map1 overview) failed");
  require(minimap.renderViewTo(frame_ctx, minimap_target, 96, 64,
                               MinimapRenderer::RenderViewParams{
                                   .map = s2->getMap(),
                                   .client_data = &client_data,
                                   .center_x = 12.0,
                                   .center_y = 12.0,
                                   .floor = 7,
                                   .zoom_step = MinimapRenderer::DEFAULT_ZOOM_STEP,
                               }),
          "minimap.renderViewTo(map2 fine) failed");
  require(minimap.renderViewTo(frame_ctx, minimap_target, 96, 64,
                               MinimapRenderer::RenderViewParams{
                                   .map = s2->getMap(),
                                   .client_data = &client_data,
                                   .center_x = 12.0,
                                   .center_y = 12.0,
                                   .floor = 7,
                                   .zoom_step = 2,
                               }),
          "minimap.renderViewTo(map2 overview) failed");
  frame_ctx.endFrame();
  rm.getStagingRing()->unmapAll();
  require(SDL_SubmitGPUCommandBuffer(cmd),
          "SDL_SubmitGPUCommandBuffer failed");

  // Tear down via SessionLifecycleManager::destroyPendingSessions() (which waits for GPU idle).
  AppLogic::SessionLifecycleManager lifecycle;
  lifecycle.setSessionDestroyCallback([&minimap](const AppLogic::EditorSession &s) {
    minimap.forgetMap(s.getMap());
  });
  lifecycle.queueSessionsForDestruction(tab_mgr.extractAllSessions());
  lifecycle.destroyPendingSessions(rm);
  require(rm.getGpuDevice()->pendingDeferredTextureCount() == 4u,
          "Expected 2 fine + 2 overview minimap textures deferred on session teardown");

  rm.release();
  sprite_mgr.shutdownGpu();
  minimap.shutdown();
  rm.flushDeferredGpuReleases();
  map_target.reset();
  minimap_target.reset();
  rm.shutdownGpu();
  validation.assertNoValidationErrors();

  std::cout << "[PASS] RenderingManager multi-session & minimap teardown "
               "with in-flight submission\n";
}

} // namespace

TME_TEST_MAIN(SdlGpuValidationAndLifecycleTests) {
  try {
    {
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
      testUiSpriteFactoryMidFrameLruEvictionKeepsTextureAliveForDraw(ctx);
      testUiSpriteFactoryBatchedFrameUploadsAndBudget(ctx);
      testUiSpriteAtlasSubregionGutterClearCacheAndAsyncWorkers(ctx);

      pipeline_cache.shutdown();
      ctx.device().shutdown();
      ctx.assertNoValidationErrors();
    }

    testSearchTargetPulseOverlayReleaseBeforeDeviceShutdown(
        OverlayTeardownMode::ReleaseGpuResources);
    testSearchTargetPulseOverlayReleaseBeforeDeviceShutdown(
        OverlayTeardownMode::SetNullContext);
    testSearchTargetPulseOverlayReleaseBeforeDeviceShutdown(
        OverlayTeardownMode::SwitchToSecondValidDevice);
    testRenderingManagerMultiSessionReleaseWithInFlightSubmission();

    std::cout << "ALL SdlGpuValidationAndLifecycleTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
