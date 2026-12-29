#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/AtlasShelfAllocator.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/ISpriteAtlasUploader.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteAsyncLoader.h"
#include "Rendering/Sprites/SpriteLoadQueue.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/ClientDataService.h"
#include "Tests/GpuTestContext.h"
#include "Tests/TestTempDir.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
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
  if (std::fabs(actual - expected) > 1e-4f) {
    throw std::runtime_error(msg + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

class MockSpriteSource final : public IO::ISpriteSource {
public:
  void registerSprite(uint32_t id, uint16_t w, uint16_t h, uint8_t tag) {
    entries_[id] = {w, h, tag};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x12345678u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = entries_.find(sprite_id);
    return it == entries_.end()
               ? std::pair<uint16_t, uint16_t>{32, 32}
               : std::pair<uint16_t, uint16_t>{it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    IO::DecodedSprite spr{it->second.w, it->second.h, {}};
    spr.rgba_data.assign(static_cast<size_t>(spr.width) * spr.height * 4u, 255);
    spr.rgba_data[0] = it->second.tag;
    spr.rgba_data[1] = static_cast<uint8_t>(sprite_id & 0xFFu);
    return spr;
  }

private:
  struct Entry {
    uint16_t w, h;
    uint8_t tag;
  };
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

class MockSpriteAtlasUploader final : public Rendering::ISpriteAtlasUploader {
public:
  struct UploadRecord {
    uint32_t sprite_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t chunk_index = 0;
    std::array<uint8_t, 4> first_pixel{};
  };

  size_t max_sprites_per_chunk = 4u;
  size_t max_bytes_per_chunk = 4u * 1024u * 1024u;
  bool fail_begin_batch = false;
  std::unordered_set<uint32_t> transient_fail_ids;

  bool in_batch = false;
  size_t current_chunk_sprites = 0;
  size_t current_chunk_bytes = 0;
  size_t batch_uploaded = 0;
  size_t total_flushes = 0;
  uint32_t chunk_counter = 0;
  std::vector<std::string> call_order;
  std::vector<UploadRecord> records;
  std::unordered_map<uint32_t, Rendering::AtlasRegion> regions;
  Rendering::AtlasShelfAllocator allocator;

  bool beginBatch() override {
    call_order.emplace_back("beginBatch");
    if (fail_begin_batch) {
      return false;
    }
    require(!in_batch, "beginBatch called while already in batch");
    in_batch = true;
    current_chunk_sprites = 0;
    current_chunk_bytes = 0;
    batch_uploaded = 0;
    return true;
  }

  const Rendering::AtlasRegion *
  uploadSprite(uint32_t sprite_id, const uint8_t *rgba_data, uint32_t width,
               uint32_t height, SDL_GPUCopyPass * /*copy_pass*/) override {
    require(in_batch, "uploadSprite called outside beginBatch/flush");
    call_order.emplace_back("uploadSprite");
    int slot_w = 0;
    int slot_h = 0;
    if (rgba_data == nullptr ||
        !Rendering::AtlasShelfAllocator::validateDimensions(
            static_cast<int>(width), static_cast<int>(height), slot_w,
            slot_h)) {
      return nullptr;
    }
    if (transient_fail_ids.erase(sprite_id) > 0) {
      return nullptr;
    }

    const size_t bytes =
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (current_chunk_sprites > 0 &&
        (current_chunk_sprites >= max_sprites_per_chunk ||
         current_chunk_bytes + bytes > max_bytes_per_chunk)) {
      flushChunkInternal();
    }

    auto placement = allocator.tryAllocateExisting(slot_w, slot_h);
    if (!placement) {
      const auto role =
          (slot_w == 1 && slot_h == 1)
              ? Rendering::AtlasShelfAllocator::LayerRole::Uniform1x1
              : Rendering::AtlasShelfAllocator::LayerRole::MultiCellShelf;
      const auto layer = allocator.addLayer(role);
      if (!layer) {
        return nullptr;
      }
      placement = allocator.allocateInNewLayer(*layer, slot_w, slot_h);
      if (!placement) {
        return nullptr;
      }
    }

    constexpr int kCellPx = Rendering::AtlasShelfAllocator::BASE_SLOT_SIZE;
    constexpr float kInvAtlas =
        1.0f / static_cast<float>(Rendering::TextureAtlas::ATLAS_SIZE);
    const int pixel_x = placement->slot_x * kCellPx;
    const int pixel_y = placement->slot_y * kCellPx;
    Rendering::AtlasRegion region{};
    region.atlas_index = static_cast<uint32_t>(placement->layer);
    region.pixel_x = pixel_x;
    region.pixel_y = pixel_y;
    region.pixel_width = static_cast<int32_t>(width);
    region.pixel_height = static_cast<int32_t>(height);
    region.slot_width = placement->slot_w;
    region.slot_height = placement->slot_h;
    region.u_min = (static_cast<float>(pixel_x) + 0.5f) * kInvAtlas;
    region.v_min = (static_cast<float>(pixel_y) + 0.5f) * kInvAtlas;
    region.u_max =
        (static_cast<float>(pixel_x + static_cast<int>(width)) - 0.5f) *
        kInvAtlas;
    region.v_max =
        (static_cast<float>(pixel_y + static_cast<int>(height)) - 0.5f) *
        kInvAtlas;

    regions[sprite_id] = region;
    UploadRecord rec{sprite_id, width, height, chunk_counter, {}};
    std::memcpy(rec.first_pixel.data(), rgba_data, 4u);
    records.push_back(rec);

    ++current_chunk_sprites;
    current_chunk_bytes += bytes;
    ++batch_uploaded;
    return &regions[sprite_id];
  }

  size_t flush(SDL_GPUCopyPass * /*copy_pass*/) override {
    require(in_batch, "flush called without active beginBatch");
    call_order.emplace_back("flush");
    (void)flushChunkInternal();
    in_batch = false;
    return std::exchange(batch_uploaded, 0u);
  }

  bool evict(uint32_t sprite_id) {
    auto it = regions.find(sprite_id);
    if (it == regions.end()) {
      return false;
    }
    const auto &r = it->second;
    constexpr int kCellPx = Rendering::AtlasShelfAllocator::BASE_SLOT_SIZE;
    allocator.free(static_cast<int>(r.atlas_index), r.pixel_x / kCellPx,
                   r.pixel_y / kCellPx, r.slot_width, r.slot_height);
    regions.erase(it);
    return true;
  }

private:
  size_t flushChunkInternal() {
    const size_t flushed = current_chunk_sprites;
    if (flushed > 0) {
      ++total_flushes;
      ++chunk_counter;
    }
    current_chunk_sprites = 0;
    current_chunk_bytes = 0;
    return flushed;
  }
};

void verifyCachedVsDynamicParity(
    const std::vector<Rendering::TileInstance> &cached,
    const std::vector<Rendering::SpriteInstance> &dynamic,
    const Rendering::AtlasManager &atlas) {
  require(cached.size() == dynamic.size(), "Cached vs dynamic count mismatch");
  for (size_t i = 0; i < cached.size(); ++i) {
    const auto &t = cached[i];
    const auto &s = dynamic[i];
    requireNear(t.x, s.x, "Quad x mismatch");
    requireNear(t.y, s.y, "Quad y mismatch");
    requireNear(t.w, s.w, "Quad w mismatch");
    requireNear(t.h, s.h, "Quad h mismatch");
    const auto *region = atlas.getRegion(t.sprite_id);
    require(region != nullptr, "Missing AtlasRegion for sprite_id");
    requireNear(s.u_min, region->u_min, "u_min mismatch");
    requireNear(s.v_min, region->v_min, "v_min mismatch");
    requireNear(s.u_max, region->u_max, "u_max mismatch");
    requireNear(s.v_max, region->v_max, "v_max mismatch");
    requireNear(s.atlas_layer, static_cast<float>(region->atlas_index),
                "atlas_layer mismatch");
  }
}

void testItemRendererCachedVsDynamicAndAnchoring(TestSupport::GpuTestContext &ctx) {
  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(1, 32, 32, 1);
  src->registerSprite(2, 64, 32, 2);
  src->registerSprite(3, 32, 64, 3);
  src->registerSprite(4, 64, 64, 4);
  src->registerSprite(10, 32, 32, 10);
  src->registerSprite(11, 64, 64, 11);
  src->registerSprite(20, 32, 32, 20);
  src->registerSprite(21, 64, 32, 21);
  src->registerSprite(22, 32, 64, 22);
  src->registerSprite(23, 64, 64, 23);
  src->registerSprite(24, 64, 32, 24);

  Services::SpriteManager sprites(src, false);
  sprites.setGpuDevice(&ctx.device());
  Rendering::SpriteBatch dummy_batch;
  Rendering::SpriteEmitter emitter(dummy_batch);
  Rendering::ItemRenderer renderer(emitter, sprites, nullptr);
  Rendering::AnimationTicks ticks{0};

  auto emitBoth = [&](const Domain::ItemType &type, float sx, float sy,
                      float size, const Domain::Item *inst = nullptr) {
    std::vector<Rendering::TileInstance> cached;
    std::vector<Rendering::SpriteInstance> dynamic;
    std::vector<uint32_t> miss_c, miss_d;
    emitter.setTileCache(&cached);
    emitter.setCache(nullptr);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_c,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);
    emitter.setTileCache(nullptr);
    emitter.setCache(&dynamic);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_d,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);
    require(miss_c == miss_d, "Missing sprites differ between cached/dynamic");
    verifyCachedVsDynamicParity(cached, dynamic, sprites.getAtlasManager());
    return std::make_pair(cached, miss_c);
  };

  const std::array<std::tuple<uint32_t, float, float>, 4> size_cases{{
      {1, 32.0f, 32.0f},
      {2, 64.0f, 32.0f},
      {3, 32.0f, 64.0f},
      {4, 64.0f, 64.0f},
  }};
  for (const auto &[sid, w, h] : size_cases) {
    Domain::ItemType t;
    t.width = 1;
    t.height = 1;
    t.draw_offset_x = 4;
    t.draw_offset_y = 2;
    t.sprite_ids = {sid};
    auto [q1, m1] = emitBoth(t, 100.0f, 200.0f, 32.0f);
    require(m1.empty() && q1.size() == 1, "Expected 1 quad at zoom 1");
    requireNear(q1[0].x, std::round(96.0f - std::max(0.0f, w - 32.0f)), "z1 x");
    requireNear(q1[0].y, std::round(198.0f - std::max(0.0f, h - 32.0f)), "z1 y");
    requireNear(q1[0].w, w, "z1 w");
    requireNear(q1[0].h, h, "z1 h");

    auto [q2, m2] = emitBoth(t, 100.0f, 200.0f, 64.0f);
    require(m2.empty() && q2.size() == 1, "Expected 1 quad at zoom 2");
    requireNear(q2[0].x, std::round(92.0f - std::max(0.0f, w - 32.0f) * 2.0f),
                "z2 x");
    requireNear(q2[0].y, std::round(196.0f - std::max(0.0f, h - 32.0f) * 2.0f),
                "z2 y");
    requireNear(q2[0].w, w * 2.0f, "z2 w");
    requireNear(q2[0].h, h * 2.0f, "z2 h");
  }

  Domain::ItemType stack_t;
  stack_t.width = 1;
  stack_t.height = 1;
  stack_t.flags = Domain::ItemFlag::Stackable;
  stack_t.sprite_ids = {10, 10, 10, 10, 10, 10, 10, 11};
  Domain::Item item_one(500, 1), item_fifty(500, 50);
  auto [q_one, _1] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_one);
  require(q_one.size() == 1 && q_one[0].sprite_id == 10 && q_one[0].w == 32.0f,
          "Stack count 1 mismatch");
  auto [q_fifty, _2] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_fifty);
  require(q_fifty.size() == 1 && q_fifty[0].sprite_id == 11 &&
              q_fifty[0].x == 18.0f && q_fifty[0].y == 18.0f &&
              q_fifty[0].w == 64.0f && q_fifty[0].h == 64.0f,
          "Stack count 50 64x64 anchoring mismatch");

  Domain::ItemType multi;
  multi.width = 2;
  multi.height = 2;
  multi.layers = 2;
  multi.sprite_ids = {20, 21, 22, 23, 24, 0, 0, 0};
  auto [qm, mm] = emitBoth(multi, 300.0f, 400.0f, 32.0f);
  require(mm.empty() && qm.size() == 5, "Expected 5 quads for 2x2x2 item");
  requireNear(qm[0].x, 300.0f, "(0,0,0) x");
  requireNear(qm[0].y, 400.0f, "(0,0,0) y");
  requireNear(qm[1].x, 268.0f, "(0,0,1) x");
  requireNear(qm[1].w, 64.0f, "(0,0,1) w");
  requireNear(qm[2].x, 204.0f, "(1,0,0) x");
  requireNear(qm[2].y, 400.0f, "(1,0,0) y");
  requireNear(qm[3].x, 300.0f, "(0,1,0) x");
  requireNear(qm[3].y, 336.0f, "(0,1,0) y");
  requireNear(qm[4].x, 204.0f, "(1,1,0) x");
  requireNear(qm[4].y, 336.0f, "(1,1,0) y");

  Domain::ItemType het;
  het.width = 2;
  het.height = 2;
  het.layers = 1;
  het.sprite_ids = {3, 4, 1, 2};
  auto [qh, mh] = emitBoth(het, 200.0f, 200.0f, 32.0f);
  require(mh.empty() && qh.size() == 4,
          "Expected 4 quads for heterogeneous 2x2 item");
  requireNear(qh[0].x, 200.0f, "het (0,0) x");
  requireNear(qh[0].y, 168.0f, "het (0,0) y");
  requireNear(qh[0].w, 32.0f, "het (0,0) w");
  requireNear(qh[0].h, 64.0f, "het (0,0) h");
  requireNear(qh[1].x, 136.0f, "het (1,0) x");
  requireNear(qh[1].y, 168.0f, "het (1,0) y");
  requireNear(qh[1].w, 64.0f, "het (1,0) w");
  requireNear(qh[1].h, 64.0f, "het (1,0) h");
  requireNear(qh[2].x, 200.0f, "het (0,1) x");
  requireNear(qh[2].y, 136.0f, "het (0,1) y");
  requireNear(qh[2].w, 32.0f, "het (0,1) w");
  requireNear(qh[2].h, 32.0f, "het (0,1) h");
  requireNear(qh[3].x, 136.0f, "het (1,1) x");
  requireNear(qh[3].y, 136.0f, "het (1,1) y");
  requireNear(qh[3].w, 64.0f, "het (1,1) w");
  requireNear(qh[3].h, 32.0f, "het (1,1) h");

  Domain::ItemType missing_multi;
  missing_multi.width = 2;
  missing_multi.height = 2;
  missing_multi.layers = 1;
  missing_multi.sprite_ids = {991, 1, 992, 993};
  auto [q_miss, missing] = emitBoth(missing_multi, 100.0f, 100.0f, 32.0f);
  require(q_miss.size() == 1 && q_miss[0].sprite_id == 1,
          "Loaded cell should emit");
  require(missing == std::vector<uint32_t>({991, 992, 993}),
          "All missing sprite IDs must be reported");
  std::cout << "[PASS] ItemRenderer cached vs dynamic parity & multi-tile anchoring\n";
}

void writeU16(std::vector<uint8_t> &out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}
void writeU32(std::vector<uint8_t> &out, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
  }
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
  writeU16(dat, 100);
  writeU16(dat, 3);
  writeU16(dat, 0);
  writeU16(dat, 0);
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1});
  writeU16(dat, 1);
  dat.insert(dat.end(), {0xFF, 1, 1, 2, 1, 1, 1});
  writeU16(dat, 501);
  writeU16(dat, 502);
  dat.insert(dat.end(), {0xFF, 2, 2, 32, 1, 1, 1, 1});
  writeU16(dat, 601);
  writeU16(dat, 602);
  writeU16(dat, 603);
  writeU16(dat, 604);
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1});
  writeU16(dat, 777);
  writeBytes(dir / "Tibia.dat", dat);

  std::vector<uint8_t> spr;
  writeU32(spr, 0xAABBCCDDu);
  writeU16(spr, 1);
  writeU32(spr, 0);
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
  require(client_data.load(dir, {}, ver, Domain::ItemDataSource::DAT).success,
          "ClientDataService::load failed");
  require(client_data.loadCreatureData(dir / "creatures.xml"),
          "loadCreatureData failed");

  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(501, 64, 64, 51);
  src->registerSprite(502, 64, 64, 52);
  src->registerSprite(601, 32, 64, 61);
  src->registerSprite(602, 64, 64, 62);
  src->registerSprite(603, 32, 32, 63);
  src->registerSprite(604, 64, 32, 64);

  Services::SpriteManager sprites(src, false);
  sprites.setGpuDevice(&ctx.device());
  Rendering::SpriteBatch batch;
  Rendering::SpriteEmitter emitter(batch);
  std::vector<Rendering::SpriteInstance> emitted;
  emitter.setCache(&emitted);
  Rendering::CreatureRenderer renderer(emitter, sprites, &client_data);
  Rendering::AnimationTicks ticks{0};
  Rendering::TileColor color{1.0f, 1.0f, 1.0f};
  std::vector<uint32_t> missing;

  Domain::Creature boss("BigBoss");
  renderer.queue(&boss, 100.0f, 100.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 1,
          "BigBoss should emit 1 quad");
  requireNear(emitted[0].x, 68.0f, "BigBoss x");
  requireNear(emitted[0].y, 68.0f, "BigBoss y");
  requireNear(emitted[0].w, 64.0f, "BigBoss w");
  requireNear(emitted[0].h, 64.0f, "BigBoss h");

  emitted.clear();
  Domain::Creature titan("Titan");
  renderer.queue(&titan, 200.0f, 200.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 4,
          "Titan should emit 4 quads");
  requireNear(emitted[0].x, 200.0f, "Titan (0,0) x");
  requireNear(emitted[0].y, 168.0f, "Titan (0,0) y");
  requireNear(emitted[0].w, 32.0f, "Titan (0,0) w");
  requireNear(emitted[0].h, 64.0f, "Titan (0,0) h");
  requireNear(emitted[1].x, 136.0f, "Titan (1,0) x");
  requireNear(emitted[1].y, 168.0f, "Titan (1,0) y");
  requireNear(emitted[1].w, 64.0f, "Titan (1,0) w");
  requireNear(emitted[1].h, 64.0f, "Titan (1,0) h");
  requireNear(emitted[2].x, 200.0f, "Titan (0,1) x");
  requireNear(emitted[2].y, 136.0f, "Titan (0,1) y");
  requireNear(emitted[2].w, 32.0f, "Titan (0,1) w");
  requireNear(emitted[2].h, 32.0f, "Titan (0,1) h");
  requireNear(emitted[3].x, 136.0f, "Titan (1,1) x");
  requireNear(emitted[3].y, 136.0f, "Titan (1,1) y");
  requireNear(emitted[3].w, 64.0f, "Titan (1,1) w");
  requireNear(emitted[3].h, 32.0f, "Titan (1,1) h");

  Domain::Creature ghost("Ghost");
  renderer.queue(&ghost, 0.0f, 0.0f, 32.0f, 0, 0, 7, ticks, color, 1.0f, 2,
                 false, 0.0f, missing);
  require(missing == std::vector<uint32_t>{777},
          "Missing outfit sprite 777 must be reported");
  std::cout << "[PASS] CreatureRenderer multi-tile & large sprite anchoring\n";
}

void testMockSpriteAtlasUploaderAndAsyncLoader() {
  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(101, 32, 32, 11);
  src->registerSprite(102, 64, 32, 22);
  src->registerSprite(103, 32, 64, 33);
  src->registerSprite(104, 64, 64, 44);
  for (uint32_t id = 200; id < 208; ++id) {
    src->registerSprite(id, 384, 384, static_cast<uint8_t>(id - 150));
  }

  // 1. Chunking + upload ordering + queue depth + alpha mask cache
  Services::SpriteAsyncLoader loader;
  require(loader.initialize(2, src), "SpriteAsyncLoader::initialize failed");
  Rendering::SpriteAlphaMaskCache alpha_cache;
  MockSpriteAtlasUploader uploader;
  uploader.max_sprites_per_chunk = 3u;
  uploader.max_bytes_per_chunk = 1024u * 1024u; // 1 MiB forces 384x384 chunk splits

  const std::vector<uint32_t> req_ids = {101, 102, 103, 104, 200, 201, 202, 999};
  loader.request(req_ids);
  loader.request(101); // duplicate pending request must be deduplicated
  require(loader.getPendingCount() == req_ids.size(),
          "Pending queue depth mismatch after deduplicated request");
  require(loader.isPending(101) && loader.isPending(999),
          "Requested IDs must report pending");

  size_t total_uploaded = 0;
  for (int attempt = 0; attempt < 250 && loader.getPendingCount() > 0; ++attempt) {
    total_uploaded += loader.process(uploader, &alpha_cache, nullptr);
    if (loader.getPendingCount() > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  require(loader.getPendingCount() == 0, "Loader queue must drain completely");
  require(loader.isFailed(999), "Missing sprite 999 must be marked failed");
  require(!loader.isFailed(102) && total_uploaded == 7u,
          "Expected 7 valid sprites uploaded through ISpriteAtlasUploader");
  require(uploader.records.size() == 7u, "Mock upload record count mismatch");
  require(uploader.total_flushes >= 2u,
          "Chunked uploader must split large batches across multiple flushes");
  require(!uploader.call_order.empty() &&
              uploader.call_order.front() == "beginBatch" &&
              uploader.call_order.back() == "flush",
          "Upload ordering must bracket calls with beginBatch -> ... -> flush");
  require(alpha_cache.hasMask(102) && alpha_cache.hasMask(200),
          "Alpha mask cache must be populated during SpriteAsyncLoader::process");
  require(uploader.regions.at(102).pixel_width == 64 &&
              uploader.regions.at(102).pixel_height == 32 &&
              uploader.regions.at(103).pixel_width == 32 &&
              uploader.regions.at(103).pixel_height == 64,
          "AtlasRegion bounds mismatch in MockSpriteAtlasUploader");

  // 2. Eviction + bounds check
  require(uploader.evict(200) && !uploader.evict(200),
          "evict must succeed once and return false when absent");
  require(uploader.beginBatch(), "Re-beginBatch failed");
  require(uploader.uploadSprite(200, nullptr, 32, 32, nullptr) == nullptr,
          "Null RGBA payload must be rejected");
  std::array<uint8_t, 16> dummy_px{};
  require(uploader.uploadSprite(200, dummy_px.data(), 0, 32, nullptr) == nullptr,
          "Zero width must be rejected");
  require(uploader.uploadSprite(200, dummy_px.data(), 8192, 32, nullptr) ==
              nullptr,
          "Oversized sprite > ATLAS_SIZE must be rejected");
  require(uploader.flush(nullptr) == 0u,
          "Failed uploads must flush 0 sprites");

  // 3. Transient failure + retry/backoff recovery
  uploader.transient_fail_ids.insert(101);
  loader.clear();
  require(!loader.isFailed(999), "clear() must reset failed sprite tracking");
  loader.request(101);
  for (int attempt = 0; attempt < 200 && loader.getPendingCount() > 0; ++attempt) {
    (void)loader.process(uploader, nullptr, nullptr);
    if (loader.getPendingCount() > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  require(loader.isFailed(101),
          "Transient uploadSprite nullptr must mark sprite failed");

  loader.clear();
  loader.request(101);
  size_t retried = 0;
  for (int attempt = 0; attempt < 200 && loader.getPendingCount() > 0; ++attempt) {
    retried += loader.process(uploader, nullptr, nullptr);
    if (loader.getPendingCount() > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  require(retried == 1u && !loader.isFailed(101),
          "Retry after clear() must upload sprite 101 cleanly");

  // 4. beginBatch failure backoff leaves pending queue clear & recoverable
  uploader.fail_begin_batch = true;
  loader.request(104);
  for (int attempt = 0; attempt < 200 && loader.getPendingCount() > 0; ++attempt) {
    require(loader.process(uploader, nullptr, nullptr) == 0u,
            "Failed beginBatch must upload 0 sprites");
    if (loader.getPendingCount() > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  uploader.fail_begin_batch = false;
  loader.request(104);
  size_t recovered = 0;
  for (int attempt = 0; attempt < 200 && loader.getPendingCount() > 0; ++attempt) {
    recovered += loader.process(uploader, nullptr, nullptr);
    if (loader.getPendingCount() > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  require(recovered == 1u, "Recovery after beginBatch failure failed");
  std::cout << "[PASS] MockSpriteAtlasUploader chunking, ordering, bounds, eviction & retry\n";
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

  require(atlas.addSpriteFromStager(101, stager, d32.data(), 32, 32, copy_pass) !=
              nullptr,
          "stage 32x32");
  require(atlas.addSpriteFromStager(102, stager, d64x32.data(), 64, 32,
                                    copy_pass) != nullptr,
          "stage 64x32");
  require(atlas.addSpriteFromStager(103, stager, d32x64.data(), 32, 64,
                                    copy_pass) != nullptr,
          "stage 32x64");
  require(atlas.addSpriteFromStager(104, stager, d64.data(), 64, 64, copy_pass) !=
              nullptr,
          "stage 64x64");
  for (uint32_t i = 0; i < 8; ++i) {
    require(atlas.addSpriteFromStager(200u + i, stager, d384.data(), 384, 384,
                                      copy_pass) != nullptr,
            "stage 384x384 overflow chunk");
  }
  require(stager.chunkCount() >= 2u,
          "Expected multi-chunk SpriteUploadStager allocation for >4MiB batch");
  stager.flush(copy_pass);
  SDL_EndGPUCopyPass(copy_pass);
  ctx.submitAndWait(cmd);
  stager.reset();

  const auto *r102 = atlas.getRegion(102);
  const auto *r103 = atlas.getRegion(103);
  const auto *r104 = atlas.getRegion(104);
  require(r102 && r102->pixel_width == 64 && r102->pixel_height == 32,
          "Atlas 64x32 bounds mismatch");
  require(r103 && r103->pixel_width == 32 && r103->pixel_height == 64,
          "Atlas 32x64 bounds mismatch");
  require(r104 && r104->pixel_width == 64 && r104->pixel_height == 64,
          "Atlas 64x64 bounds mismatch");

  std::vector<uint8_t> layer0_rgba;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), atlas.getTexture(),
              Rendering::TextureAtlas::ATLAS_SIZE,
              Rendering::TextureAtlas::ATLAS_SIZE, layer0_rgba,
              r102->atlas_index),
          "GpuReadback on TextureAtlas layer failed");
  const size_t px_idx =
      (static_cast<size_t>(r102->pixel_y + 16) *
           Rendering::TextureAtlas::ATLAS_SIZE +
       static_cast<size_t>(r102->pixel_x + 32)) *
      4u;
  require(layer0_rgba[px_idx] == 22u,
          "TextureAtlas GPU readback pixel mismatch for 64x32 sprite");

  atlas.evictSprite(102);
  require(!atlas.hasSprite(102) && atlas.getRegion(102) == nullptr,
          "AtlasManager::evictSprite failed");
  require(atlas.addSprite(102, d64x32.data(), 64, 32, nullptr) != nullptr &&
              atlas.hasSprite(102),
          "AtlasManager re-add after evictSprite failed");

  stager.shutdown();
  atlas.shutdown();
  std::cout << "[PASS] Real AtlasManager + SpriteUploadStager multi-chunk upload & eviction\n";
}

} // namespace

int main() {
  try {
    TestSupport::GpuTestContext ctx(true);
    testItemRendererCachedVsDynamicAndAnchoring(ctx);
    testCreatureRendererAnchoring(ctx);
    testMockSpriteAtlasUploaderAndAsyncLoader();
    testRealAtlasManagerStagerAndGpuReadback(ctx);
    ctx.assertZeroValidationErrors();
    std::cout << "LargeSpriteRenderTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LargeSpriteRenderTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
