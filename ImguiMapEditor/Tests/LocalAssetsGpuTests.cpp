#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/ItemType.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/LocalAssetsFixture.h"
#include "Tests/RenderCacheTestHelpers.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using TestSupport::RenderCacheHelpers::countPixelDiffs;
using TestSupport::RenderCacheHelpers::readTarget;
using TestSupport::RenderCacheHelpers::renderCachedChunk;
using TestSupport::RenderCacheHelpers::renderDynamicChunk;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testLargeSprite1525Gpu(TestSupport::GpuTestContext &ctx,
                            const fs::path &catalog_path) {
  std::string err;
  auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  require(store != nullptr, "Local ProtobufSpriteStore failed: " + err);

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
            "Missing local spriteType " + std::to_string(t));
  }

  constexpr std::array<std::pair<int, int>, 4> expected_dims{
      {{32, 32}, {32, 64}, {64, 32}, {64, 64}}};

  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "Local AtlasManager init failed");
  Services::UiSpriteFactory ui_factory(store);
  ui_factory.setGpuDevice(&ctx.device());
  Rendering::OverlaySpriteCache overlay(store, &ctx.device());

  for (size_t t = 0; t < 4; ++t) {
    const uint32_t id = sample_ids[t];
    auto dec = store->loadDecodedSprite(id);
    require(dec && dec->valid(),
            "Local decode failed for sprite " + std::to_string(id));
    require(dec->width == expected_dims[t].first &&
                dec->height == expected_dims[t].second,
            "Local sprite dims mismatch");

    const auto *reg =
        atlas.addSprite(id, dec->rgba_data.data(), dec->width, dec->height);
    require(reg && reg->pixel_width == dec->width &&
                reg->pixel_height == dec->height,
            "Local AtlasManager upload dims mismatch");

    auto &ov = overlay.getTextureOrPlaceholder(id);
    require(ov.getWidth() == dec->width && ov.getHeight() == dec->height,
            "Local OverlaySpriteCache dims mismatch");
  }

  Domain::ItemType multi;
  multi.client_id = 9999;
  multi.width = 2;
  multi.height = 2;
  multi.sprite_ids = {sample_ids[0], sample_ids[2], sample_ids[1],
                      sample_ids[3]};
  auto *comp_tex = ui_factory.getItemTexture(&multi);
  require(comp_tex && comp_tex->getWidth() == 96 && comp_tex->getHeight() == 96,
          "Local UiSpriteFactory 2x2 mixed dimensions mismatch");
  require(atlas.getAtlasVersion() == 1,
          "Local sample upload should fit inside initial pre-allocated layers");

  overlay.clearCache();
  ui_factory.clearCache();
  atlas.shutdown();
  std::cout << "[LocalAssets 15.25 GPU] Verified 32x32, 32x64, 64x32, 64x64 "
               "sprites through AtlasManager + UiSpriteFactory + "
               "OverlaySpriteCache\n";
}

void testReal1525IdleAnimatedCreatureParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, const fs::path &client_dir) {
  Services::ClientDataService cd;
  Domain::ClientVersion cv;
  cv.setVersion(1525);
  cv.setClientPath(client_dir);
  auto res = cd.load(client_dir, {}, cv, Domain::ItemDataSource::Protobuf,
                     nullptr, true);
  require(res.success, "Failed to load 15.25 client data: " + res.error);

  uint32_t anim_look = 0;
  for (uint32_t id = 1; id < 2000; ++id) {
    const auto *od = cd.getOutfitData(id);
    if (od && od->has_frame_groups && od->idle_frames > 1 &&
        !od->idle_sprite_ids.empty() && od->layers >= 2) {
      anim_look = id;
      break;
    }
  }
  require(anim_look != 0, "No idle-animated colorized outfit found in 15.25");

  TestHarness::ScopedTempDir tmp("tme_local_assets_creatures");
  const fs::path tmp_xml = tmp.path / "creatures.xml";
  {
    std::ofstream out(tmp_xml);
    out << "<creatures><creature name=\"TestHero\" type=\"monster\" looktype=\""
        << anim_look
        << "\" lookhead=\"94\" lookbody=\"114\" looklegs=\"79\" lookfeet=\"95\" "
           "lookaddons=\"0\"/></creatures>\n";
  }
  require(cd.loadCreatureData(tmp_xml), "Failed to load temp creatures.xml");

  Services::SpriteManager sm(cd.getSpriteSource(), true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");

  Domain::ChunkedMap map;
  auto *tile = map.getOrCreateTile(2, 2, 7);
  auto creature = std::make_unique<Domain::Creature>();
  creature->name = "TestHero";
  creature->direction = 2;
  tile->setCreature(std::move(creature));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Services::ViewSettings settings;
  settings.show_creatures = true;
  Rendering::TileRenderer tr(batch, sm, &cd, &settings);
  Rendering::ChunkRenderingStrategy strategy(tr, batch, sm);
  Rendering::RenderState state(&cd);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");

  constexpr int W = 128, H = 128;
  Rendering::GpuRenderTarget rt_c(ctx.device().handle());
  Rendering::GpuRenderTarget rt_d(ctx.device().handle());
  require(rt_c.resize(W, H) && rt_d.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp =
      glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);
  const uint64_t vkey =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  std::vector<uint32_t> missing;
  int rendered = 0;

  uint32_t orig_base = 0;
  std::vector<std::vector<uint8_t>> frames;
  for (int64_t ms : {int64_t(0), int64_t(450), int64_t(900)}) {
    Rendering::AnimationTicks ticks{};
    ticks.global_ms = ms;
    ticks.creature_ms = ms;

    auto *cached = renderCachedChunk(ctx, pipelines, staging, strategy, batch,
                                     sm, state, *chunk, 7, vkey, ticks, true,
                                     true, rt_c, mvp, missing, rendered);
    require(cached && !cached->creature_animated_patches.empty(),
            "Expected creature_animated_patches for lookType=" +
                std::to_string(anim_look));
    if (ms == 0) {
      orig_base = cached->base_instance;
    } else {
      require(cached->base_instance == orig_base, "Idle creature rebuilt chunk");
    }

    renderDynamicChunk(ctx, staging, strategy, batch, sm, state, *chunk, 7,
                       vkey, ticks, true, true, rt_d, mvp, missing, rendered);
    auto px_c = readTarget(ctx, rt_c);
    auto px_d = readTarget(ctx, rt_d);
    require(countPixelDiffs(px_c, px_d) == 0,
            "Idle creature parity failed at ms=" + std::to_string(ms));
    frames.push_back(std::move(px_c));
  }
  require(countPixelDiffs(frames[0], frames[1]) > 0 ||
              countPixelDiffs(frames[1], frames[2]) > 0,
          "Idle creature pixels did not change across timestamps");
  state.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[LocalAssets 15.25 GPU] Idle-animated colorized creature parity "
               "verified (lookType="
            << anim_look << ")\n";
}

} // namespace

int main() {
  try {
    const auto root_dir =
        TestSupport::LocalAssets::requireLocalAssetsRootOrSkip(
            "LocalAssetsGpuTests");
    if (!root_dir.has_value()) {
      return TestSupport::LocalAssets::kSkipReturnCode;
    }

    const fs::path client_dir = *root_dir / "tibia-client-15.25.0a00a0";
    const fs::path catalog_path = client_dir / "assets" / "catalog-content.json";
    std::error_code ec;
    if (!fs::exists(catalog_path, ec)) {
      return TestSupport::LocalAssets::reportSkippedDataset(
          "LocalAssetsGpuTests",
          "tibia-client-15.25.0a00a0/assets/catalog-content.json not found under " +
              MapEditor::Utils::fromUtf8Path(*root_dir));
    }

    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    testLargeSprite1525Gpu(ctx, catalog_path);
    testReal1525IdleAnimatedCreatureParity(ctx, pipelines, staging, client_dir);

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "LocalAssetsGpuTests PASSED (2 local GPU asset checks executed)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LocalAssetsGpuTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
