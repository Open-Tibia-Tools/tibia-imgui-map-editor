#pragma once

#include "Domain/Chunk.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace TestSupport::RenderCacheHelpers {

namespace detail {

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

} // namespace detail

[[nodiscard]] inline std::vector<uint8_t>
readTarget(TestSupport::GpuTestContext &ctx,
           const MapEditor::Rendering::GpuRenderTarget &t) {
  std::vector<uint8_t> out;
  detail::requireCheck(t.isValid(), "Invalid GpuRenderTarget");
  detail::requireCheck(
      MapEditor::Rendering::GpuReadback::downloadTextureRgba(
          ctx.device(), t.texture(), static_cast<uint32_t>(t.getWidth()),
          static_cast<uint32_t>(t.getHeight()), out),
      "GpuReadback failed");
  return out;
}

[[nodiscard]] inline size_t countPixelDiffs(const std::vector<uint8_t> &a,
                                            const std::vector<uint8_t> &b) {
  detail::requireCheck(a.size() == b.size(), "Buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

inline MapEditor::Rendering::ChunkSpriteCache::CachedChunk *renderCachedChunk(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuPipelineCache &pipelines,
    MapEditor::Rendering::GpuStagingRing &staging,
    MapEditor::Rendering::ChunkRenderingStrategy &strategy,
    MapEditor::Rendering::SpriteBatch &batch,
    MapEditor::Services::SpriteManager &sm,
    MapEditor::Rendering::RenderState &state, const MapEditor::Domain::Chunk &chunk,
    int floor_z, uint64_t vkey, const MapEditor::Rendering::AnimationTicks &ticks,
    bool anim_items, bool anim_creatures,
    MapEditor::Rendering::GpuRenderTarget &rt, const glm::mat4 &mvp,
    std::vector<uint32_t> &missing, int &rendered) {
  MapEditor::Rendering::MultiDrawIndirectRenderer mdi;
  staging.reset();
  detail::requireCheck(staging.mapBatch(true),
                       "renderCachedChunk: mapBatch failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  detail::requireCheck(cp != nullptr, "SDL_BeginGPUCopyPass failed");
  MapEditor::Rendering::ChunkRenderingStrategy::Context ctx_c(
      state, ticks, missing, rendered, floor_z, 0.0f, chunk, vkey, anim_items,
      anim_creatures);
  auto *cached = strategy.renderCached(chunk, ctx_c, cp, &staging);
  detail::requireCheck(state.chunk_cache.prepareSpriteIdPatches(cp, staging),
                       "prepareSpriteIdPatches failed");
  const bool has_draw =
      cached && cached->instance_count > 0u &&
      cached->slab_index != MapEditor::Rendering::ChunkSpriteCache::INVALID_SLOT;
  if (has_draw) {
    detail::requireCheck(mdi.initialize(ctx.device()),
                         "MultiDrawIndirectRenderer::initialize failed");
    mdi.addDrawRange(cached->base_instance, cached->instance_count);
    detail::requireCheck(mdi.prepareIndirectDraws(cp, &staging),
                         "prepareIndirectDraws failed");
  }
  SDL_EndGPUCopyPass(cp);
  staging.unmapAll();
  state.chunk_cache.dispatchSpriteIdPatches(cmd, pipelines);

  const SDL_GPUColorTargetInfo ct =
      rt.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  detail::requireCheck(rp != nullptr, "SDL_BeginGPURenderPass failed");
  if (has_draw) {
    batch.beginTiles(mvp);
    batch.recordTileSetup(cmd, rp, sm.getAtlasManager(), sm.getSpriteLUT(),
                          rt.format());
    mdi.drawIndirect(rp, state.chunk_cache.getSlabBuffer(cached->slab_index),
                     0u, static_cast<uint32_t>(mdi.getCommandCount()));
  }
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
  return cached;
}

inline void renderDynamicChunk(
    TestSupport::GpuTestContext &ctx,
    MapEditor::Rendering::GpuStagingRing &staging,
    MapEditor::Rendering::ChunkRenderingStrategy &strategy,
    MapEditor::Rendering::SpriteBatch &batch,
    MapEditor::Services::SpriteManager &sm,
    MapEditor::Rendering::RenderState &state, const MapEditor::Domain::Chunk &chunk,
    int floor_z, uint64_t vkey, const MapEditor::Rendering::AnimationTicks &ticks,
    bool anim_items, bool anim_creatures,
    MapEditor::Rendering::GpuRenderTarget &rt, const glm::mat4 &mvp,
    std::vector<uint32_t> &missing, int &rendered) {
  staging.reset();
  detail::requireCheck(staging.mapBatch(true),
                       "renderDynamicChunk: mapBatch failed");
  batch.begin(mvp);
  MapEditor::Rendering::ChunkRenderingStrategy::Context ctx_d(
      state, ticks, missing, rendered, floor_z, 0.0f, chunk, vkey, anim_items,
      anim_creatures);
  strategy.renderDynamic(chunk, ctx_d);
  staging.unmapAll();

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  detail::requireCheck(cp != nullptr, "SDL_BeginGPUCopyPass failed");
  batch.prepare(cp);
  SDL_EndGPUCopyPass(cp);

  const SDL_GPUColorTargetInfo ct =
      rt.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  detail::requireCheck(rp != nullptr, "SDL_BeginGPURenderPass failed");
  batch.record(cmd, rp, sm.getAtlasManager(), rt.format());
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
}

} // namespace TestSupport::RenderCacheHelpers
