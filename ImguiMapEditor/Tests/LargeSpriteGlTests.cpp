#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "IO/ISpriteSource.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Resources/TextureAtlas.h"
#include "Rendering/Sprites/CreatureSpriteService.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Services/StoragePaths.h"
#include "Tests/GpuTestContext.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

void requireNear(float actual, float expected, const std::string &msg) {
  if (std::fabs(actual - expected) > 1e-6f) {
    throw std::runtime_error(msg + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  void registerSprite(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g,
                      uint8_t b) {
    entries_[id] = Entry{w, h, r, g, b};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFEBABEu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end()) {
      return {32, 32};
    }
    return {it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    IO::DecodedSprite spr;
    spr.width = it->second.w;
    spr.height = it->second.h;
    spr.rgba_data.resize(static_cast<size_t>(spr.width) * spr.height * 4u);
    for (size_t i = 0; i < static_cast<size_t>(spr.width) * spr.height; ++i) {
      spr.rgba_data[i * 4 + 0] = it->second.r;
      spr.rgba_data[i * 4 + 1] = it->second.g;
      spr.rgba_data[i * 4 + 2] = it->second.b;
      spr.rgba_data[i * 4 + 3] = 255;
    }
    return spr;
  }

private:
  struct Entry {
    uint16_t w = 32;
    uint16_t h = 32;
    uint8_t r = 0, g = 0, b = 0;
  };
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

void testShadersAndBatchPipeline(TestSupport::GpuTestContext &ctx,
                                 Rendering::GpuPipelineCache &pipelines,
                                 Rendering::GpuStagingRing &staging) {
  require(pipelines.getOrCreate(Rendering::PipelineId::TileBatchPreserveDest,
                                Rendering::GpuRenderTarget::FORMAT) != nullptr,
          "tile_batch pipeline creation failed");
  require(pipelines.getOrCreate(Rendering::PipelineId::SpriteBatchPreserveDest,
                                Rendering::GpuRenderTarget::FORMAT) != nullptr,
          "sprite_batch pipeline creation failed");

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  batch.shutdown();
}

void testStagerAtlasUnInsetUvsAndRender(TestSupport::GpuTestContext &ctx,
                                        Rendering::GpuPipelineCache &pipelines,
                                        Rendering::GpuStagingRing &staging) {
  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "AtlasManager::initialize failed");

  Rendering::SpriteUploadStager stager;
  require(stager.initialize(ctx.device().handle(), 4u * 1024u * 1024u),
          "SpriteUploadStager::initialize failed");
  require(stager.beginBatch(true), "SpriteUploadStager::beginBatch failed");

  auto makeSolidRgba = [](int w, int h, uint8_t rgb) {
    std::vector<uint8_t> buf(static_cast<size_t>(w) * h * 4u, rgb);
    for (size_t i = 3; i < buf.size(); i += 4u) {
      buf[i] = 255u;
    }
    return buf;
  };
  std::vector<uint8_t> px32 = makeSolidRgba(32, 32, 200);
  std::vector<uint8_t> px64x32 = makeSolidRgba(64, 32, 210);
  std::vector<uint8_t> px32x64 = makeSolidRgba(32, 64, 220);
  std::vector<uint8_t> px64 = makeSolidRgba(64, 64, 230);

  SDL_GPUCommandBuffer *cmd_up = ctx.acquireCommandBuffer();
  SDL_GPUCopyPass *cp_up = SDL_BeginGPUCopyPass(cmd_up);
  require(cp_up != nullptr, "SDL_BeginGPUCopyPass failed");
  require(atlas.addSpriteFromStager(10, stager, px32.data(), 32, 32, cp_up) !=
              nullptr,
          "stage 32x32 failed");
  require(atlas.addSpriteFromStager(11, stager, px64x32.data(), 64, 32, cp_up) !=
              nullptr,
          "stage 64x32 failed");
  require(atlas.addSpriteFromStager(12, stager, px32x64.data(), 32, 64, cp_up) !=
              nullptr,
          "stage 32x64 failed");
  require(atlas.addSpriteFromStager(13, stager, px64.data(), 64, 64, cp_up) !=
              nullptr,
          "stage 64x64 failed");
  stager.flush(cp_up);
  SDL_EndGPUCopyPass(cp_up);
  ctx.submitAndWait(cmd_up);
  stager.reset();

  // INITIAL_LAYERS (2) pre-allocated; 1 Uniform1x1 + 1 MultiCellShelf active; 0 expansions
  require(atlas.getAllocatedLayerCount() == Rendering::TextureAtlas::INITIAL_LAYERS,
          "Expected pre-allocated GPU layers to match INITIAL_LAYERS, got " +
              std::to_string(atlas.getAllocatedLayerCount()));
  require(atlas.getLayerCount() == 2,
          "Expected 2 active layers (Uniform1x1 + MultiCellShelf), got " +
              std::to_string(atlas.getLayerCount()));
  require(atlas.getAtlasVersion() == 1,
          "Atlas version must remain 1 without expansion");

  constexpr float inv_atlas =
      1.0f / static_cast<float>(Rendering::TextureAtlas::ATLAS_SIZE);
  struct ExpectedDims {
    uint32_t id;
    int32_t w;
    int32_t h;
    int32_t sw;
    int32_t sh;
  };
  const std::array<ExpectedDims, 4> expected{{
      {10, 32, 32, 1, 1},
      {11, 64, 32, 2, 1},
      {12, 32, 64, 1, 2},
      {13, 64, 64, 2, 2},
  }};
  for (const auto &e : expected) {
    const auto *reg = atlas.getRegion(e.id);
    require(reg != nullptr,
            "Missing AtlasRegion for sprite " + std::to_string(e.id));
    require(reg->pixel_width == e.w && reg->pixel_height == e.h,
            "AtlasRegion pixel dimensions mismatch");
    require(reg->slot_width == e.sw && reg->slot_height == e.sh,
            "AtlasRegion slot dimensions mismatch");
    requireNear(reg->u_min, static_cast<float>(reg->pixel_x) * inv_atlas,
                "u_min must be exact un-inset");
    requireNear(reg->v_min, static_cast<float>(reg->pixel_y) * inv_atlas,
                "v_min must be exact un-inset");
    requireNear(reg->u_max,
                static_cast<float>(reg->pixel_x + e.w) * inv_atlas,
                "u_max must be exact un-inset");
    requireNear(reg->v_max,
                static_cast<float>(reg->pixel_y + e.h) * inv_atlas,
                "v_max must be exact un-inset");
  }

  Rendering::SpriteAtlasLUT lut;
  require(lut.initialize(ctx.device()), "SpriteAtlasLUT::initialize failed");
  for (const auto &e : expected) {
    lut.stageUpdate(e.id, *atlas.getRegion(e.id));
  }
  lut.flushDirty(ctx.device());

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");

  constexpr int kW = 128;
  constexpr int kH = 128;
  Rendering::GpuRenderTarget rt_dyn(ctx.device().handle());
  Rendering::GpuRenderTarget rt_cached(ctx.device().handle());
  require(rt_dyn.resize(kW, kH) && rt_cached.resize(kW, kH),
          "GpuRenderTarget::resize failed");
  const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(kW),
                                    static_cast<float>(kH), 0.0f, -1.0f, 1.0f);

  // Dynamic SpriteBatch render
  {
    staging.reset();
    require(staging.mapBatch(true), "mapBatch dynamic failed");
    batch.begin(proj);
    batch.draw(0.0f, 0.0f, 64.0f, 32.0f, *atlas.getRegion(11));
    batch.draw(32.0f, 0.0f, 64.0f, 64.0f, *atlas.getRegion(13));
    staging.unmapAll();

    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    batch.prepare(cp);
    SDL_EndGPUCopyPass(cp);

    const SDL_GPUColorTargetInfo ct =
        rt_dyn.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    batch.record(cmd, rp, atlas, rt_dyn.format());
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  // Cached TileInstance + ChunkSpriteCache + MDI render
  Rendering::ChunkSpriteCache chunk_cache;
  chunk_cache.setGpuDevice(&ctx.device());
  auto *cached = chunk_cache.getOrCreate(0, 0, 7);
  require(cached != nullptr, "ChunkSpriteCache::getOrCreate failed");
  std::vector<Rendering::TileInstance> tiles(2);
  tiles[0].x = 0.0f; tiles[0].y = 0.0f; tiles[0].w = 64.0f; tiles[0].h = 32.0f;
  tiles[0].sprite_id = 11;
  tiles[1].x = 32.0f; tiles[1].y = 0.0f; tiles[1].w = 64.0f; tiles[1].h = 64.0f;
  tiles[1].sprite_id = 13;

  {
    Rendering::MultiDrawIndirectRenderer mdi;
    require(mdi.initialize(ctx.device()),
            "MultiDrawIndirectRenderer::initialize failed");
    staging.reset();
    require(staging.mapBatch(true), "mapBatch cached failed");
    SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    require(cp != nullptr, "SDL_BeginGPUCopyPass failed");
    require(chunk_cache.uploadTiles(cached, tiles, cp, &staging),
            "ChunkSpriteCache::uploadTiles failed");
    mdi.addDrawRange(cached->base_instance, cached->instance_count);
    require(mdi.prepareIndirectDraws(cp, &staging),
            "prepareIndirectDraws failed");
    SDL_EndGPUCopyPass(cp);
    staging.unmapAll();

    const SDL_GPUColorTargetInfo ct =
        rt_cached.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
    require(rp != nullptr, "SDL_BeginGPURenderPass failed");
    batch.beginTiles(proj);
    batch.recordTileSetup(cmd, rp, atlas, lut, rt_cached.format());
    mdi.drawIndirect(rp, chunk_cache.getSlabBuffer(cached->slab_index), 0u,
                     static_cast<uint32_t>(mdi.getCommandCount()));
    SDL_EndGPURenderPass(rp);
    ctx.submitAndWait(cmd);
  }

  std::vector<uint8_t> px_dyn, px_cached;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), rt_dyn.texture(), kW, kH, px_dyn) &&
              Rendering::GpuReadback::downloadTextureRgba(
                  ctx.device(), rt_cached.texture(), kW, kH, px_cached),
          "GpuReadback failed");
  require(px_dyn == px_cached,
          "LargeSprite dynamic vs cached parity mismatch");
  require(px_dyn[16 * kW * 4 + 16 * 4] == 210u &&
              px_dyn[48 * kW * 4 + 64 * 4] == 230u,
          "LargeSprite rendered pixel values mismatch");

  chunk_cache.clear();
  batch.shutdown();
  lut.shutdown();
  stager.shutdown();
  atlas.shutdown();
}

void testCompositorsAndOverlayCache(TestSupport::GpuTestContext &ctx) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->registerSprite(1, 32, 32, 255, 0, 0);
  src->registerSprite(2, 64, 32, 0, 255, 0);
  src->registerSprite(3, 32, 64, 0, 0, 255);
  src->registerSprite(4, 64, 64, 255, 255, 0);
  src->registerSprite(5, 64, 64, 255, 255, 0); // outfit template

  // 1. UiSpriteFactory item compositing (1x1 64x32 and 2x2 mixed -> 96x96)
  Services::UiSpriteFactory ui_factory(src);
  ui_factory.setGpuDevice(&ctx.device());
  Domain::ItemType item_single;
  item_single.client_id = 1001;
  item_single.width = 1;
  item_single.height = 1;
  item_single.sprite_ids = {2};
  auto *tex_single = ui_factory.getItemTexture(&item_single);
  require(tex_single && tex_single->getWidth() == 64 &&
              tex_single->getHeight() == 32,
          "UiSpriteFactory 1x1 64x32 dimensions mismatch");

  Domain::ItemType item_multi;
  item_multi.client_id = 1002;
  item_multi.width = 2;
  item_multi.height = 2;
  item_multi.sprite_ids = {1, 2, 3, 4}; // col_w={32,64}=96, row_h={32,64}=96
  auto *tex_multi = ui_factory.getItemTexture(&item_multi);
  require(tex_multi && tex_multi->getWidth() == 96 &&
              tex_multi->getHeight() == 96,
          "UiSpriteFactory 2x2 mixed dimensions mismatch (expected 96x96)");

  // 2. CreatureSpriteService + UiSpriteFactory outfit compositing
  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "AtlasManager::initialize failed");
  Services::CreatureSpriteService creature_svc(src, atlas);
  creature_svc.setGpuDevice(&ctx.device());
  auto *outfit_tex =
      creature_svc.getColorizedOutfitSprite(4, 5, 10, 20, 30, 40);
  require(outfit_tex && outfit_tex->getWidth() == 64 &&
              outfit_tex->getHeight() == 64,
          "CreatureSpriteService 64x64 texture mismatch");

  const auto [outfit_reg, outfit_lut_id] =
      creature_svc.getColorizedOutfitRegionWithId(4, 5, 10, 20, 30, 40);
  require(outfit_reg &&
              outfit_lut_id >=
                  Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE &&
              outfit_reg->pixel_width == 64 &&
              outfit_reg->pixel_height == 64,
          "CreatureSpriteService 64x64 AtlasRegion+ID mismatch");

  IO::DatItemFragment outfit_dat;
  outfit_dat.id = 77;
  outfit_dat.width = 2;
  outfit_dat.height = 2;
  outfit_dat.layers = 1;
  outfit_dat.pattern_x = 1;
  outfit_dat.sprite_ids = {1, 2, 3, 4};
  Domain::Outfit outfit;
  outfit.lookType = 77;
  outfit.lookHead = 1;
  outfit.lookBody = 2;
  outfit.lookLegs = 3;
  outfit.lookFeet = 4;
  auto *comp_creature = ui_factory.getOutfitTexture(&outfit_dat, outfit, 2);
  require(comp_creature && comp_creature->getWidth() == 96 &&
              comp_creature->getHeight() == 96,
          "UiSpriteFactory 2x2 outfit dimensions mismatch");

  // 3. OverlaySpriteCache + GpuReadback pixel verification
  Rendering::OverlaySpriteCache overlay_cache(src, &ctx.device());
  auto &ov2 = overlay_cache.getTextureOrPlaceholder(2);
  auto &ov4 = overlay_cache.getTextureOrPlaceholder(4);
  require(ov2.getWidth() == 64 && ov2.getHeight() == 32,
          "OverlaySpriteCache 64x32 dimensions mismatch");
  require(ov4.getWidth() == 64 && ov4.getHeight() == 64,
          "OverlaySpriteCache 64x64 dimensions mismatch");

  std::vector<uint8_t> ov2_rgba;
  auto *ov2_tex = reinterpret_cast<SDL_GPUTexture *>(
      static_cast<uintptr_t>(ov2.textureHandle().raw));
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), ov2_tex, 64u, 32u, ov2_rgba),
          "GpuReadback failed on OverlaySpriteCache 64x32 texture");
  require(ov2_rgba[0] == 0u && ov2_rgba[1] == 255u && ov2_rgba[2] == 0u &&
              ov2_rgba[3] == 255u,
          "OverlaySpriteCache 64x32 pixel color mismatch");

  overlay_cache.clearCache();
  creature_svc.clearCache();
  atlas.shutdown();
  ui_factory.clearCache();
}

fs::path resolveTestyDir() {
  fs::path testy_dir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
  char *raw = nullptr;
  size_t len = 0;
  if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
    if (*raw != '\0') {
      testy_dir = raw;
    }
    std::free(raw);
  }
#else
  if (const char *env_dir = std::getenv("TME_TESTY_DIR")) {
    if (*env_dir != '\0') {
      testy_dir = env_dir;
    }
  }
#endif
  return testy_dir;
}

void testConditionalTesty1525Gpu(TestSupport::GpuTestContext &ctx) {
  const fs::path catalog_path = resolveTestyDir() / "tibia-client-15.25.0a00a0" /
                                "assets" / "catalog-content.json";
  if (!fs::exists(catalog_path)) {
    std::cout << "[LargeSpriteGlTests] Skipping Testy 15.25 GPU check "
                 "(catalog not found)\n";
    return;
  }

  std::string err;
  auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  require(store != nullptr, "Testy ProtobufSpriteStore failed: " + err);

  std::array<uint32_t, 4> sample_ids{0, 0, 0, 0};
  for (const auto &sheet : store->sheets()) {
    if (sheet.spriteType < 4 && sample_ids[sheet.spriteType] == 0) {
      const uint32_t id = (sheet.firstSpriteId == 0 && sheet.lastSpriteId >= 1)
                              ? 1u
                              : sheet.firstSpriteId;
      if (id != 0) {
        sample_ids[sheet.spriteType] = id;
      }
    }
  }
  for (uint8_t t = 0; t < 4; ++t) {
    require(sample_ids[t] != 0,
            "Missing Testy spriteType " + std::to_string(t));
  }

  constexpr std::array<std::pair<int, int>, 4> expected_dims{
      {{32, 32}, {32, 64}, {64, 32}, {64, 64}}};

  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "Testy AtlasManager init failed");
  Services::UiSpriteFactory ui_factory(store);
  ui_factory.setGpuDevice(&ctx.device());
  Rendering::OverlaySpriteCache overlay(store, &ctx.device());

  for (size_t t = 0; t < 4; ++t) {
    const uint32_t id = sample_ids[t];
    auto dec = store->loadDecodedSprite(id);
    require(dec && dec->valid(),
            "Testy decode failed for sprite " + std::to_string(id));
    require(dec->width == expected_dims[t].first &&
                dec->height == expected_dims[t].second,
            "Testy sprite dims mismatch");

    const auto *reg =
        atlas.addSprite(id, dec->rgba_data.data(), dec->width, dec->height);
    require(reg && reg->pixel_width == dec->width &&
                reg->pixel_height == dec->height,
            "Testy AtlasManager upload dims mismatch");

    auto &ov = overlay.getTextureOrPlaceholder(id);
    require(ov.getWidth() == dec->width && ov.getHeight() == dec->height,
            "Testy OverlaySpriteCache dims mismatch");
  }

  Domain::ItemType multi;
  multi.client_id = 9999;
  multi.width = 2;
  multi.height = 2;
  multi.sprite_ids = {sample_ids[0], sample_ids[2], sample_ids[1],
                      sample_ids[3]};
  auto *comp_tex = ui_factory.getItemTexture(&multi);
  require(comp_tex && comp_tex->getWidth() == 96 && comp_tex->getHeight() == 96,
          "Testy UiSpriteFactory 2x2 mixed dimensions mismatch");
  require(atlas.getAtlasVersion() == 1,
          "Testy sample upload should fit inside initial pre-allocated layers");

  overlay.clearCache();
  ui_factory.clearCache();
  atlas.shutdown();
  std::cout << "[Testy 15.25 GPU] Verified 32x32, 32x64, 64x32, 64x64 sprites "
               "through AtlasManager + UiSpriteFactory + OverlaySpriteCache\n";
}

} // namespace

int main() {
  try {
    TestSupport::GpuTestContext ctx(true);
    const fs::path shader_dir = Services::StoragePaths::findBundledShadersDir();
    Rendering::GpuPipelineCache pipelines;
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testShadersAndBatchPipeline(ctx, pipelines, staging);
    testStagerAtlasUnInsetUvsAndRender(ctx, pipelines, staging);
    testCompositorsAndOverlayCache(ctx);
    testConditionalTesty1525Gpu(ctx);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "LargeSpriteGlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LargeSpriteGlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
