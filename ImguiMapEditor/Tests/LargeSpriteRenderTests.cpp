#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteAsyncLoader.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestTempDir.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool condition, const std::string &msg) {
  if (!condition) throw std::runtime_error(msg);
}

void requireNear(float actual, float expected, const std::string &msg) {
  if (std::fabs(actual - expected) > 1e-4f) {
    throw std::runtime_error(msg + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

void requireQuad(const Rendering::TileInstance &q, float x, float y, float w,
                 float h, const std::string &label) {
  requireNear(q.x, x, label + " x");
  requireNear(q.y, y, label + " y");
  requireNear(q.w, w, label + " w");
  requireNear(q.h, h, label + " h");
}

class MockSpriteSource final : public IO::ISpriteSource {
public:
  void registerSprite(uint32_t id, uint16_t w, uint16_t h, uint8_t tag) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_[id] = {w, h, tag};
    max_id_ = std::max(max_id_, id);
  }
  void failNextLoad(uint32_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    transient_fail_ids_.insert(id);
  }
  uint32_t getSpriteCount() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return max_id_;
  }
  uint32_t getSignature() const override { return 0x12345678u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(sprite_id);
    return it == entries_.end() ? std::pair<uint16_t, uint16_t>{32, 32}
                                : std::pair<uint16_t, uint16_t>{it->second.w,
                                                                it->second.h};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    Entry entry{};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (transient_fail_ids_.erase(sprite_id) > 0u) return std::nullopt;
      auto it = entries_.find(sprite_id);
      if (it == entries_.end()) return std::nullopt;
      entry = it->second;
    }
    IO::DecodedSprite spr{entry.w, entry.h, {}};
    const size_t px_count = static_cast<size_t>(spr.width) * spr.height;
    spr.rgba_data.resize(px_count * 4u);
    const uint8_t id_lo = static_cast<uint8_t>(sprite_id & 0xFFu);
    for (size_t i = 0; i < px_count; ++i) {
      spr.rgba_data[i * 4u + 0u] = entry.tag;
      spr.rgba_data[i * 4u + 1u] = id_lo;
      spr.rgba_data[i * 4u + 2u] = 200u;
      spr.rgba_data[i * 4u + 3u] = 255u;
    }
    return spr;
  }

private:
  struct Entry { uint16_t w = 32, h = 32; uint8_t tag = 0; };
  mutable std::mutex mutex_;
  std::unordered_map<uint32_t, Entry> entries_;
  std::unordered_set<uint32_t> transient_fail_ids_;
  uint32_t max_id_ = 0;
};

void renderCachedTiles(TestSupport::GpuTestContext &ctx,
                       Rendering::GpuStagingRing &staging,
                       Rendering::SpriteBatch &batch,
                       const Rendering::AtlasManager &atlas,
                       const Rendering::SpriteAtlasLUT &lut,
                       const std::vector<Rendering::TileInstance> &tiles,
                       Rendering::GpuRenderTarget &target,
                       const glm::mat4 &proj) {
  Rendering::ChunkSpriteCache chunk_cache;
  chunk_cache.setGpuDevice(&ctx.device());
  auto *cached = chunk_cache.getOrCreate(0, 0, 7);
  require(cached != nullptr, "ChunkSpriteCache::getOrCreate failed");

  Rendering::MultiDrawIndirectRenderer mdi;
  require(mdi.initialize(ctx.device()), "MDI initialize failed");

  staging.reset();
  require(staging.mapBatch(true), "mapBatch cached failed");
  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
  require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
  require(chunk_cache.uploadTiles(cached, tiles, cp, &staging), "uploadTiles");
  mdi.addDrawRange(cached->base_instance, cached->instance_count);
  require(mdi.prepareIndirectDraws(cp, &staging), "prepareIndirectDraws");
  SDL_EndGPUCopyPass(cp);
  staging.unmapAll();

  const SDL_GPUColorTargetInfo ct =
      target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
  SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
  require(rp != nullptr, "SDL_BeginGPURenderPass failed");
  batch.beginTiles(proj);
  batch.recordTileSetup(cmd, rp, atlas, lut, target.format());
  mdi.drawIndirect(rp, chunk_cache.getSlabBuffer(cached->slab_index), 0u,
                   static_cast<uint32_t>(mdi.getCommandCount()));
  SDL_EndGPURenderPass(rp);
  ctx.submitAndWait(cmd);
  chunk_cache.clear();
}

void testItemRendererCachedVsDynamicAndAnchoring(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(1, 32, 32, 11);
  src->registerSprite(2, 64, 32, 22);
  src->registerSprite(3, 32, 64, 33);
  src->registerSprite(4, 64, 64, 44);
  src->registerSprite(10, 32, 32, 60);
  src->registerSprite(11, 64, 64, 71);
  src->registerSprite(20, 32, 32, 80);
  src->registerSprite(21, 64, 32, 81);
  src->registerSprite(22, 32, 64, 82);
  src->registerSprite(23, 64, 64, 83);
  src->registerSprite(24, 64, 32, 84);

  Services::SpriteManager sprites(src, false);
  sprites.setGpuDevice(&ctx.device());

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging), "SpriteBatch");
  Rendering::SpriteEmitter emitter(batch);
  Rendering::ItemRenderer renderer(emitter, sprites, nullptr);
  Rendering::AnimationTicks ticks{0};

  constexpr int kTargetDim = 512;
  Rendering::GpuRenderTarget rt_dyn(ctx.device().handle());
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  require(rt_dyn.resize(kTargetDim, kTargetDim) &&
              rt_cached.resize(kTargetDim, kTargetDim),
          "GpuRenderTarget::resize failed");
  const glm::mat4 proj =
      glm::ortho(0.0f, static_cast<float>(kTargetDim),
                 static_cast<float>(kTargetDim), 0.0f, -1.0f, 1.0f);

  auto emitBoth = [&](const Domain::ItemType &type, float sx, float sy,
                      float size, const Domain::Item *inst = nullptr) {
    std::vector<Rendering::TileInstance> cached;
    std::vector<uint32_t> miss_c, miss_d;
    emitter.setTileCache(&cached);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_c,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);

    staging.reset();
    require(staging.mapBatch(true), "mapBatch dynamic failed");
    batch.begin(proj);
    emitter.setTileCache(nullptr);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_d,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);
    require(miss_c == miss_d, "Missing sprites differ between cached/dynamic");

    if (!cached.empty()) {
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
      require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
      batch.prepare(cp);
      SDL_EndGPUCopyPass(cp);

      const SDL_GPUColorTargetInfo ct =
          rt_dyn.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
      SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
      require(rp != nullptr, "SDL_BeginGPURenderPass failed");
      batch.record(cmd, rp, sprites.getAtlasManager(), rt_dyn.format());
      SDL_EndGPURenderPass(rp);
      ctx.submitAndWait(cmd);
      require(batch.getSpriteCount() == static_cast<int>(cached.size()),
              "Dynamic SpriteBatch emitted count mismatch");

      renderCachedTiles(ctx, staging, batch, sprites.getAtlasManager(),
                        sprites.getSpriteLUT(), cached, rt_cached, proj);

      std::vector<uint8_t> px_dyn, px_cached;
      require(Rendering::GpuReadback::downloadTextureRgba(
                  ctx.device(), rt_dyn.texture(), kTargetDim, kTargetDim,
                  px_dyn) &&
                  Rendering::GpuReadback::downloadTextureRgba(
                      ctx.device(), rt_cached.texture(), kTargetDim, kTargetDim,
                      px_cached),
              "GpuReadback failed for cached/dynamic parity");
      require(px_dyn == px_cached,
              "ItemRenderer cached vs dynamic GPU framebuffer mismatch");
      bool has_lit = false;
      for (size_t i = 0; i < px_dyn.size(); i += 4u) {
        if (px_dyn[i] != 0u || px_dyn[i + 1u] != 0u || px_dyn[i + 2u] != 0u) {
          has_lit = true;
          break;
        }
      }
      require(has_lit, "Rendered item framebuffer must contain non-black pixels");
    }
    return std::make_pair(cached, miss_c);
  };

  const std::array<std::tuple<uint32_t, float, float>, 4> size_cases{
      {{1, 32.0f, 32.0f}, {2, 64.0f, 32.0f}, {3, 32.0f, 64.0f}, {4, 64.0f, 64.0f}}};
  for (const auto &[sid, w, h] : size_cases) {
    Domain::ItemType t;
    t.width = 1; t.height = 1; t.draw_offset_x = 4; t.draw_offset_y = 2;
    t.sprite_ids = {sid};
    auto [q1, m1] = emitBoth(t, 100.0f, 200.0f, 32.0f);
    require(m1.empty() && q1.size() == 1, "Expected 1 quad at zoom 1");
    requireQuad(q1[0], std::round(96.0f - std::max(0.0f, w - 32.0f)),
                std::round(198.0f - std::max(0.0f, h - 32.0f)), w, h, "z1");

    auto [q2, m2] = emitBoth(t, 100.0f, 200.0f, 64.0f);
    require(m2.empty() && q2.size() == 1, "Expected 1 quad at zoom 2");
    requireQuad(q2[0], std::round(92.0f - std::max(0.0f, w - 32.0f) * 2.0f),
                std::round(196.0f - std::max(0.0f, h - 32.0f) * 2.0f), w * 2.0f,
                h * 2.0f, "z2");
  }

  Domain::ItemType stack_t;
  stack_t.width = 1; stack_t.height = 1;
  stack_t.flags = Domain::ItemFlag::Stackable;
  stack_t.sprite_ids = {10, 10, 10, 10, 10, 10, 10, 11};
  Domain::Item item_one(500, 1), item_fifty(500, 50);
  auto [q_one, _1] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_one);
  require(q_one.size() == 1 && q_one[0].sprite_id == 10 && q_one[0].w == 32.0f,
          "Stack count 1 mismatch");
  auto [q_fifty, _2] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_fifty);
  require(q_fifty.size() == 1 && q_fifty[0].sprite_id == 11, "Stack 50 id");
  requireQuad(q_fifty[0], 18.0f, 18.0f, 64.0f, 64.0f, "Stack 50");

  Domain::ItemType multi;
  multi.width = 2; multi.height = 2; multi.layers = 2;
  multi.sprite_ids = {20, 21, 22, 23, 24, 0, 0, 0};
  auto [qm, mm] = emitBoth(multi, 300.0f, 400.0f, 32.0f);
  require(mm.empty() && qm.size() == 5, "Expected 5 quads for 2x2x2 item");
  requireNear(qm[0].x, 300.0f, "(0,0,0) x"); requireNear(qm[0].y, 400.0f, "(0,0,0) y");
  requireNear(qm[1].x, 268.0f, "(0,0,1) x"); requireNear(qm[1].w, 64.0f, "(0,0,1) w");
  requireNear(qm[2].x, 204.0f, "(1,0,0) x"); requireNear(qm[2].y, 400.0f, "(1,0,0) y");
  requireNear(qm[3].x, 300.0f, "(0,1,0) x"); requireNear(qm[3].y, 336.0f, "(0,1,0) y");
  requireNear(qm[4].x, 204.0f, "(1,1,0) x"); requireNear(qm[4].y, 336.0f, "(1,1,0) y");

  Domain::ItemType het;
  het.width = 2; het.height = 2; het.layers = 1;
  het.sprite_ids = {3, 4, 1, 2};
  auto [qh, mh] = emitBoth(het, 200.0f, 200.0f, 32.0f);
  require(mh.empty() && qh.size() == 4, "Expected 4 quads for heterogeneous 2x2");
  requireQuad(qh[0], 200.0f, 168.0f, 32.0f, 64.0f, "het (0,0)");
  requireQuad(qh[1], 136.0f, 168.0f, 64.0f, 64.0f, "het (1,0)");
  requireQuad(qh[2], 200.0f, 136.0f, 32.0f, 32.0f, "het (0,1)");
  requireQuad(qh[3], 136.0f, 136.0f, 64.0f, 32.0f, "het (1,1)");

  Domain::ItemType missing_multi;
  missing_multi.width = 2; missing_multi.height = 2; missing_multi.layers = 1;
  missing_multi.sprite_ids = {991, 1, 992, 993};
  auto [q_miss, missing] = emitBoth(missing_multi, 100.0f, 100.0f, 32.0f);
  require(q_miss.size() == 1 && q_miss[0].sprite_id == 1, "Loaded cell emits");
  require(missing == std::vector<uint32_t>({991, 992, 993}), "Missing IDs");
  batch.shutdown();
  sprites.shutdownGpu();
  std::cout << "[PASS] ItemRenderer GPU cached vs dynamic parity & multi-tile anchoring\n";
}

void writeU16(std::vector<uint8_t> &out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}
void writeU32(std::vector<uint8_t> &out, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}
void writeBytes(const fs::path &p, const std::vector<uint8_t> &bytes) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  require(f.is_open(), "Failed to create " + p.string());
  f.write(reinterpret_cast<const char *>(bytes.data()),
          static_cast<std::streamsize>(bytes.size()));
}

void testCreatureRendererAnchoring(TestSupport::GpuTestContext &ctx) {
  TestHarness::ScopedTempDir tmp("tme-large-sprite-render");
  const fs::path &dir = tmp.path;

  std::vector<uint8_t> dat;
  writeU32(dat, 0x11223344u);
  writeU16(dat, 100); writeU16(dat, 3); writeU16(dat, 0); writeU16(dat, 0);
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1}); writeU16(dat, 1);
  dat.insert(dat.end(), {0xFF, 1, 1, 2, 1, 1, 1}); writeU16(dat, 501); writeU16(dat, 502);
  dat.insert(dat.end(), {0xFF, 2, 2, 32, 1, 1, 1, 1});
  writeU16(dat, 601); writeU16(dat, 602); writeU16(dat, 603); writeU16(dat, 604);
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1}); writeU16(dat, 777);
  writeBytes(dir / "Tibia.dat", dat);

  std::vector<uint8_t> spr;
  writeU32(spr, 0xAABBCCDDu); writeU16(spr, 1); writeU32(spr, 0);
  writeBytes(dir / "Tibia.spr", spr);

  const std::string xml = R"(<?xml version="1.0"?>
<creatures><monsters>
  <monster name="BigBoss" looktype="1"/>
  <monster name="Titan" looktype="2"/>
  <monster name="Ghost" looktype="3"/>
</monsters></creatures>)";
  writeBytes(dir / "creatures.xml", {xml.begin(), xml.end()});

  Domain::ClientVersion ver(0, 740, "7.40", 1);
  Services::ClientDataService client_data;
  require(client_data.load(dir, {}, ver, Domain::ItemDataSource::DAT).success, "DAT load");
  require(client_data.loadCreatureData(dir / "creatures.xml"), "creatures.xml load");

  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(501, 64, 64, 51); src->registerSprite(502, 64, 64, 52);
  src->registerSprite(601, 32, 64, 61); src->registerSprite(602, 64, 64, 62);
  src->registerSprite(603, 32, 32, 63); src->registerSprite(604, 64, 32, 64);

  Services::SpriteManager sprites(src, false);
  sprites.setGpuDevice(&ctx.device());
  Rendering::SpriteBatch batch;
  Rendering::SpriteEmitter emitter(batch);
  std::vector<Rendering::TileInstance> emitted;
  emitter.setTileCache(&emitted);
  Rendering::CreatureRenderer renderer(emitter, sprites, &client_data);
  Rendering::AnimationTicks ticks{0};
  Rendering::TileColor color{1.0f, 1.0f, 1.0f};
  std::vector<uint32_t> missing;

  Domain::Creature boss("BigBoss");
  renderer.queue(&boss, 100.0f, 100.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 1, "BigBoss should emit 1 quad");
  require(emitted[0].sprite_id >=
              Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE,
          "BigBoss LUT sprite_id out of colorized range");
  requireQuad(emitted[0], 68.0f, 68.0f, 64.0f, 64.0f, "BigBoss");

  emitted.clear();
  Domain::Creature titan("Titan");
  renderer.queue(&titan, 200.0f, 200.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 4, "Titan should emit 4 quads");
  requireQuad(emitted[0], 200.0f, 168.0f, 32.0f, 64.0f, "Titan (0,0)");
  requireQuad(emitted[1], 136.0f, 168.0f, 64.0f, 64.0f, "Titan (1,0)");
  requireQuad(emitted[2], 200.0f, 136.0f, 32.0f, 32.0f, "Titan (0,1)");
  requireQuad(emitted[3], 136.0f, 136.0f, 64.0f, 32.0f, "Titan (1,1)");

  Domain::Creature ghost("Ghost");
  renderer.queue(&ghost, 0.0f, 0.0f, 32.0f, 0, 0, 7, ticks, color, 1.0f, 2,
                 false, 0.0f, missing);
  require(missing == std::vector<uint32_t>{777}, "Missing outfit sprite 777");
  sprites.shutdownGpu();
  std::cout << "[PASS] CreatureRenderer multi-tile & large sprite anchoring\n";
}

void testRealGpuAsyncStreamingPipeline(TestSupport::GpuTestContext &ctx,
                                       Rendering::GpuPipelineCache &pipelines,
                                       Rendering::GpuStagingRing &staging) {
  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(101, 32, 32, 11);
  src->registerSprite(102, 64, 32, 22);
  src->registerSprite(103, 32, 64, 33);
  src->registerSprite(104, 64, 64, 44);
  src->registerSprite(105, 32, 32, 77);
  for (uint32_t id = 200; id < 208; ++id) {
    src->registerSprite(id, 384, 384, static_cast<uint8_t>(id - 150));
  }

  // 1. End-to-end SpriteManager async streaming -> SpriteLoadQueue ->
  //    SpriteAsyncLoader::process -> SpriteUploadStager/GpuStagingRing ->
  //    AtlasManager -> SpriteAtlasLUT -> SpriteAlphaMaskCache -> GPU readback.
  Services::SpriteManager sprites(src, false);
  sprites.setGpuDevice(&ctx.device());
  require(sprites.initializeAsync(2), "SpriteManager::initializeAsync failed");

  const std::vector<uint32_t> req_ids = {
      101, 102, 103, 104, 200, 201, 202, 203, 204, 205, 206, 207, 999};
  sprites.requestSpritesAsync(req_ids);
  require(sprites.getSpriteRegion(101) == nullptr,
          "getSpriteRegion must return nullptr while sprite 101 is async pending");

  auto anyLoading = [&](const std::vector<uint32_t> &ids) {
    return std::any_of(ids.begin(), ids.end(),
                       [&](uint32_t id) { return sprites.isLoading(id); });
  };

  size_t total_uploaded = 0;
  for (int attempt = 0; attempt < 400 && anyLoading(req_ids); ++attempt) {
    total_uploaded += sprites.processAsyncLoads();
    if (anyLoading(req_ids))
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  total_uploaded += sprites.processAsyncLoads();
  require(ctx.device().waitForIdle(), "waitForIdle failed after async drain");

  require(!anyLoading(req_ids), "Async sprite queue must drain completely");
  require(sprites.isFailed(999) && sprites.getLoadedRegion(999) == nullptr,
          "Missing sprite 999 must be marked failed");
  require(!sprites.isFailed(102) && total_uploaded == 12u,
          "Expected 12 valid sprites uploaded through real GPU async pipeline");

  const auto *r102 = sprites.getLoadedRegion(102);
  const auto *r103 = sprites.getLoadedRegion(103);
  const auto *r104 = sprites.getLoadedRegion(104);
  const auto *r200 = sprites.getLoadedRegion(200);
  require(r102 && r102->pixel_width == 64 && r102->pixel_height == 32 &&
              r103 && r103->pixel_width == 32 && r103->pixel_height == 64 &&
              r104 && r104->pixel_width == 64 && r104->pixel_height == 64 &&
              r200 && r200->pixel_width == 384 && r200->pixel_height == 384,
          "AtlasRegion bounds mismatch after async GPU upload");
  require(sprites.getAlphaMaskCache().hasMask(102) &&
              sprites.getAlphaMaskCache().hasMask(200),
          "Alpha mask cache must be populated during processAsyncLoads");
  require(sprites.getSpriteLUT().isInitialized() &&
              sprites.getSpriteLUT().pendingDirtyCount() == 0u,
          "SpriteAtlasLUT must be initialized and flushed after processAsyncLoads");

  std::vector<uint8_t> atlas_layer_rgba;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), sprites.getAtlasManager().getTexture(),
              Rendering::TextureAtlas::ATLAS_SIZE,
              Rendering::TextureAtlas::ATLAS_SIZE, atlas_layer_rgba,
              r102->atlas_index),
          "GpuReadback on async-uploaded atlas layer failed");
  const size_t idx102 =
      (static_cast<size_t>(r102->pixel_y + 16) *
           Rendering::TextureAtlas::ATLAS_SIZE +
       static_cast<size_t>(r102->pixel_x + 32)) *
      4u;
  require(atlas_layer_rgba[idx102 + 0u] == 22u &&
              atlas_layer_rgba[idx102 + 1u] == 102u &&
              atlas_layer_rgba[idx102 + 2u] == 200u &&
              atlas_layer_rgba[idx102 + 3u] == 255u,
          "Async-uploaded 64x32 atlas texel mismatch");

  // Verify GPU shader sampling via SpriteAtlasLUT using cached TileInstance.
  {
    Rendering::SpriteBatch batch;
    require(batch.initialize(ctx.device(), pipelines, staging), "SpriteBatch LUT");
    Rendering::GpuRenderTarget rt(ctx.device().handle());
    require(rt.resize(128, 128), "GpuRenderTarget::resize failed");
    const glm::mat4 proj = glm::ortho(0.0f, 128.0f, 128.0f, 0.0f, -1.0f, 1.0f);
    std::vector<Rendering::TileInstance> tiles(1);
    tiles[0].x = 16.0f; tiles[0].y = 16.0f;
    tiles[0].w = 64.0f; tiles[0].h = 32.0f;
    tiles[0].sprite_id = 102;
    renderCachedTiles(ctx, staging, batch, sprites.getAtlasManager(),
                      sprites.getSpriteLUT(), tiles, rt, proj);
    std::vector<uint8_t> rendered;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), rt.texture(), 128u, 128u, rendered),
            "GpuReadback failed for async LUT tile render");
    const size_t px = (32u * 128u + 48u) * 4u;
    require(rendered[px + 0u] == 22u && rendered[px + 1u] == 102u &&
                rendered[px + 2u] == 200u && rendered[px + 3u] == 255u,
            "Async-streamed SpriteAtlasLUT rendered pixel mismatch");
    batch.shutdown();
  }

  // 2. Transient failure -> clearCache() -> recovery through explicit copy_pass
  src->failNextLoad(105);
  sprites.requestSpritesAsync({105});
  for (int attempt = 0; attempt < 200 && sprites.isLoading(105); ++attempt) {
    (void)sprites.processAsyncLoads();
    if (sprites.isLoading(105))
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  require(sprites.isFailed(105), "Transient failure must mark sprite 105 failed");

  sprites.clearCache();
  require(!sprites.isFailed(999) && !sprites.isFailed(105),
          "clearCache() must reset failed sprite tracking");

  sprites.requestSpritesAsync({105});
  size_t retried = 0;
  for (int attempt = 0; attempt < 200 && sprites.isLoading(105); ++attempt) {
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed for copy_pass recovery");
    retried += sprites.processAsyncLoads(cp);
    SDL_EndGPUCopyPass(cp);
    ctx.submitAndWait(cmd);
    if (sprites.isLoading(105))
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const auto *r105 = sprites.getLoadedRegion(105);
  require(retried == 1u && r105 != nullptr && !sprites.isFailed(105),
          "Retry after clearCache() via explicit copy_pass failed");

  // 3. Uninitialized GPU device guard on SpriteAsyncLoader
  Services::SpriteAsyncLoader uninit_loader;
  require(uninit_loader.initialize(1, src), "uninit SpriteAsyncLoader init");
  uninit_loader.request(101);
  Rendering::AtlasManager dummy_atlas;
  require(uninit_loader.process(dummy_atlas, nullptr, nullptr, nullptr) == 0u,
          "process() without GpuDevice must return 0 safely");
  uninit_loader.clear();

  sprites.shutdownGpu();
  std::cout << "[PASS] Real GPU async streaming (SpriteLoadQueue -> SpriteAsyncLoader -> AtlasManager -> SpriteAtlasLUT -> Render)\n";
}

void testRealAtlasManagerStagerAndGpuReadback(TestSupport::GpuTestContext &ctx) {
  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "AtlasManager::initialize failed");

  Rendering::SpriteUploadStager stager;
  require(stager.initialize(ctx.device().handle(), 4u * 1024u * 1024u),
          "SpriteUploadStager::initialize failed");
  require(stager.beginBatch(true), "SpriteUploadStager::beginBatch failed");

  std::vector<uint8_t> d32(32u * 32u * 4u, 11);
  std::vector<uint8_t> d64x32(64u * 32u * 4u, 22);
  std::vector<uint8_t> d32x64(32u * 64u * 4u, 33);
  std::vector<uint8_t> d64(64u * 64u * 4u, 44);
  std::vector<uint8_t> d384(384u * 384u * 4u, 55);

  SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd);
  require(copy_pass != nullptr, "SDL_BeginGPUCopyPass failed");

  require(atlas.addSpriteFromStager(101, stager, d32.data(), 32, 32, copy_pass) != nullptr, "stage 32x32");
  require(atlas.addSpriteFromStager(102, stager, d64x32.data(), 64, 32, copy_pass) != nullptr, "stage 64x32");
  require(atlas.addSpriteFromStager(103, stager, d32x64.data(), 32, 64, copy_pass) != nullptr, "stage 32x64");
  require(atlas.addSpriteFromStager(104, stager, d64.data(), 64, 64, copy_pass) != nullptr, "stage 64x64");
  for (uint32_t i = 0; i < 8; ++i) {
    require(atlas.addSpriteFromStager(200u + i, stager, d384.data(), 384, 384,
                                      copy_pass) != nullptr,
            "stage 384x384 overflow chunk");
  }
  require(stager.chunkCount() >= 2u,
          "Expected multi-chunk SpriteUploadStager allocation for >4MiB batch");
  stager.flush(copy_pass);

  // Immediately reuse the stager in a second batch within the same copy pass
  // (verifies GpuStagingRing rewindAll + single-cycle isolation of offset 0).
  require(stager.beginBatch(true), "beginBatch failed for second batch");
  std::vector<uint8_t> d32_b(32u * 32u * 4u, 88);
  const auto *r109 =
      atlas.addSpriteFromStager(109, stager, d32_b.data(), 32, 32, copy_pass);
  require(r109 != nullptr, "stage second-batch 32x32 failed");
  stager.flush(copy_pass);

  SDL_EndGPUCopyPass(copy_pass);
  ctx.submitAndWait(cmd);
  stager.reset();

  const auto *r101 = atlas.getRegion(101);
  const auto *r102 = atlas.getRegion(102);
  const auto *r103 = atlas.getRegion(103);
  const auto *r104 = atlas.getRegion(104);
  require(r101 && r101->pixel_width == 32 && r101->pixel_height == 32 &&
              r102 && r102->pixel_width == 64 && r102->pixel_height == 32 &&
              r103 && r103->pixel_width == 32 && r103->pixel_height == 64 &&
              r104 && r104->pixel_width == 64 && r104->pixel_height == 64,
          "Atlas sprite bounds mismatch");

  auto sampleAtlasR = [&](const Rendering::AtlasRegion *r, int dx, int dy) {
    std::vector<uint8_t> rgba;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(), atlas.getTexture(),
                Rendering::TextureAtlas::ATLAS_SIZE,
                Rendering::TextureAtlas::ATLAS_SIZE, rgba, r->atlas_index),
            "GpuReadback on TextureAtlas layer failed");
    const size_t idx =
        (static_cast<size_t>(r->pixel_y + dy) *
             Rendering::TextureAtlas::ATLAS_SIZE +
         static_cast<size_t>(r->pixel_x + dx)) *
        4u;
    return rgba[idx];
  };
  require(sampleAtlasR(r102, 32, 16) == 22u, "64x32 GPU readback mismatch");
  require(sampleAtlasR(r101, 16, 16) == 11u,
          "First-batch offset-0 sprite must not be overwritten by second batch");
  require(sampleAtlasR(r109, 16, 16) == 88u,
          "Second-batch SpriteUploadStager readback pixel mismatch");

  atlas.evictSprite(102);
  require(!atlas.hasSprite(102) && atlas.getRegion(102) == nullptr,
          "AtlasManager::evictSprite failed");
  require(atlas.addSprite(102, d64x32.data(), 64, 32, nullptr) != nullptr &&
              atlas.hasSprite(102),
          "AtlasManager re-add after evictSprite failed");

  stager.shutdown();
  atlas.shutdown();
  std::cout << "[PASS] Real AtlasManager + SpriteUploadStager multi-chunk upload, reuse & eviction\n";
}

} // namespace

TME_TEST_MAIN(LargeSpriteRenderTests) {
  try {
    TestSupport::GpuTestContext ctx(true);
    const fs::path shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    Rendering::GpuPipelineCache pipelines;
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testItemRendererCachedVsDynamicAndAnchoring(ctx, pipelines, staging);
    testCreatureRendererAnchoring(ctx);
    testRealGpuAsyncStreamingPipeline(ctx, pipelines, staging);
    testRealAtlasManagerStagerAndGpuReadback(ctx);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "LargeSpriteRenderTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LargeSpriteRenderTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
