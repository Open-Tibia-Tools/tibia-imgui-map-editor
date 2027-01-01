#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/PatternCalculator.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/SubtypePattern.h"
#include "IO/ISpriteSource.h"
#include "IO/MountXmlReader.h"
#include "IO/SprReader.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Domain/ItemFactory.h"
#include "Services/StoragePaths.h"
#include "Services/Visual/ItemSpriteRasterizer.h"
#include "Tests/TestTempDir.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "Utils/ImageBlending.h"
#include "Tests/TestEntry.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class MemorySpriteSource final : public IO::ISpriteSource {
public:
  void addSolid(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g,
                uint8_t b, uint8_t a) {
    IO::DecodedSprite s;
    s.width = w;
    s.height = h;
    s.rgba_data.resize(static_cast<size_t>(w) * h * 4u);
    for (size_t i = 0; i < s.rgba_data.size(); i += 4u) {
      s.rgba_data[i + 0] = r;
      s.rgba_data[i + 1] = g;
      s.rgba_data[i + 2] = b;
      s.rgba_data[i + 3] = a;
    }
    sprites_[id] = std::move(s);
    if (id > max_id_) {
      max_id_ = id;
    }
  }

  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFEBABEu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = sprites_.find(id);
    if (it == sprites_.end()) {
      return {32, 32};
    }
    return {it->second.width, it->second.height};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites_.find(id);
    if (it == sprites_.end()) {
      return std::nullopt;
    }
    return it->second;
  }

private:
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites_;
  uint32_t max_id_ = 0;
};

void testFluidAndPatterns() {
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_NONE,
                                             Domain::FluidMapping::Tfs) == 0,
          "NONE->0");
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_WATER,
                                             Domain::FluidMapping::Tfs) == 1,
          "WATER->1");
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_BLOOD,
                                             Domain::FluidMapping::Tfs) == 2,
          "BLOOD->2");
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_BEER,
                                             Domain::FluidMapping::Tfs) == 3,
          "BEER->3");
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_SLIME,
                                             Domain::FluidMapping::Tfs) == 4,
          "SLIME->4");
  require(Domain::serverFluidToSpritePattern(Domain::LIQUID_MANAFLUID,
                                             Domain::FluidMapping::Tfs) == 7,
          "MANA->7");

  Domain::ItemType hang;
  hang.flags = Domain::ItemFlag::IsHangable;
  hang.pattern_x = 3;
  Domain::MapPatternContext hctx;
  hctx.hook_east = true;
  require(Domain::calculateMapPattern(hang, hctx).x == 2, "Hangable east hook");
  hang.pattern_x = 2; // east hook (2) >= pat_x -> clamp to 0
  require(Domain::calculateMapPattern(hang, hctx).x == 0, "Hangable clamp");
  require(Domain::calculateUiPattern(hang, std::nullopt,
                                     Domain::FluidMapping::Tfs)
                  .x == 1,
          "UI hangable default px=1");

  Domain::ItemType fluid;
  fluid.group = Domain::ItemGroup::Fluid;
  fluid.pattern_x = 4;
  fluid.pattern_y = 2;
  Domain::MapPatternContext fctx;
  fctx.has_subtype = true;
  fctx.subtype = Domain::LIQUID_MANAFLUID; // idx 7 -> (3, 1)
  auto fp = Domain::calculateMapPattern(fluid, fctx);
  require(fp.x == 3 && fp.y == 1 && fp.z == 0, "Fluid mana map pattern");
  auto ui_fp = Domain::calculateUiPattern(
      fluid, std::nullopt, Domain::FluidMapping::Tfs); // default WATER -> idx 1 -> (1,0)
  require(ui_fp.x == 1 && ui_fp.y == 0, "Fluid UI default water");

  // P0-07: Canary 4x3 (12-pattern) fluid sheet slots: 8=Ink, 9=Chocolate, 10=Candy, 11=blank
  Domain::ItemType canary_fluid;
  canary_fluid.group = Domain::ItemGroup::Fluid;
  canary_fluid.pattern_x = 4;
  canary_fluid.pattern_y = 3;
  Domain::MapPatternContext cfctx;
  cfctx.has_subtype = true;
  cfctx.fluid_mapping = Domain::FluidMapping::Canary;

  cfctx.subtype = Domain::SequentialFluids::kInk; // 18 -> slot 8 -> (0, 2)
  auto c_ink = Domain::calculateMapPattern(canary_fluid, cfctx);
  require(c_ink.x == 0 && c_ink.y == 2, "Canary 4x3 Ink (18) -> (0,2)");

  cfctx.subtype = Domain::SequentialFluids::kChocolate; // 20 -> slot 9 -> (1, 2)
  auto c_choc = Domain::calculateMapPattern(canary_fluid, cfctx);
  require(c_choc.x == 1 && c_choc.y == 2, "Canary 4x3 Chocolate (20) -> (1,2)");

  cfctx.subtype = Domain::SequentialFluids::kCandy; // 19 -> slot 10 -> (2, 2)
  auto c_candy = Domain::calculateMapPattern(canary_fluid, cfctx);
  require(c_candy.x == 2 && c_candy.y == 2, "Canary 4x3 Candy (19) -> (2,2)");

  cfctx.subtype = Domain::SequentialFluids::kBlood; // 5 -> slot 2 -> (2, 0)
  auto c_blood = Domain::calculateMapPattern(canary_fluid, cfctx);
  require(c_blood.x == 2 && c_blood.y == 0, "Canary Blood (5) -> (2,0)");

  // Canary UI pattern helper with explicit FluidMapping
  auto ui_candy = Domain::calculateUiPattern(
      canary_fluid, Domain::SequentialFluids::kCandy, Domain::FluidMapping::Canary);
  require(ui_candy.x == 2 && ui_candy.y == 2, "UI Canary 4x3 Candy -> (2,2)");

  // Classic 4x2 (8-pattern) OTB sheet must NOT index slot >= 8
  auto classic_ink = Domain::calculateMapPattern(fluid, Domain::MapPatternContext{
      .subtype = Domain::SequentialFluids::kInk,
      .has_subtype = true,
      .fluid_mapping = Domain::FluidMapping::Canary,
  });
  require(classic_ink.x == 0 && classic_ink.y == 0, "Canary 4x2 Ink falls back to slot 0");

  Domain::ItemType stack;
  stack.flags = Domain::ItemFlag::Stackable;
  stack.pattern_x = 4;
  stack.pattern_y = 2;
  Domain::MapPatternContext sctx;
  sctx.has_subtype = true;
  sctx.subtype = 50; // idx 7 -> (3, 1)
  auto sp = Domain::calculateMapPattern(stack, sctx);
  require(sp.x == 3 && sp.y == 1, "Stackable 50 map pattern");
  auto ui_sp = Domain::calculateUiPattern(
      stack, std::nullopt, Domain::FluidMapping::Tfs); // representative idx 2 -> (2, 0)
  require(ui_sp.x == 2 && ui_sp.y == 0, "Stackable UI representative");

  Domain::ItemType ground;
  ground.pattern_x = 4;
  ground.pattern_y = 4;
  Domain::MapPatternContext gctx;
  gctx.tile_x = -1;
  gctx.tile_y = -2;
  auto gp = Domain::calculateMapPattern(ground, gctx);
  require(gp.x == 3 && gp.y == 2, "Negative coord euclidean mod");

  std::cout << "[PASS] FluidColorMap & PatternCalculator\n";
}

void testItemFactoryAndBlending() {
  Domain::ItemType stack;
  stack.flags = Domain::ItemFlag::Stackable;
  auto s_item = Domain::ItemFactory::create(2148, &stack);
  require(s_item && s_item->getCount() == 1, "Stackable default count==1");

  Domain::ItemType fluid;
  fluid.group = Domain::ItemGroup::Fluid;
  auto f_item = Domain::ItemFactory::create(2006, &fluid);
  require(f_item && f_item->getSubtype() == 0, "Fluid default subtype==0");

  auto c_item = Domain::ItemFactory::create(2160, &stack, {.subtype = uint16_t{65535}});
  require(c_item && c_item->getSubtype() == 65535,
          "ItemFactory must preserve uint16_t subtype up to 65535");

  Domain::ItemType charged;
  charged.charges = 5;
  auto zero_charges = Domain::ItemFactory::create(2200, &charged, {.charges = uint16_t{0}});
  require(zero_charges && zero_charges->getCharges() == 0,
          "ItemFactory must preserve explicit 0 charges on chargeable item");
  auto explicit_charges = Domain::ItemFactory::create(2200, &charged, {.charges = uint16_t{12}});
  require(explicit_charges && explicit_charges->getCharges() == 12,
          "ItemFactory must apply explicit non-zero charges on chargeable item");

  // Straight-alpha Porter-Duff src-over transparent
  uint8_t src[4] = {200, 100, 50, 128};
  uint8_t dst[4] = {0, 0, 0, 0};
  Utils::ImageBlending::blendPixel(src, dst);
  require(dst[3] == 128, "Straight-alpha blend must keep dst alpha == 128");
  require(dst[0] == 200 && dst[1] == 100 && dst[2] == 50,
          "Straight-alpha blend over transparent must preserve RGB");

  std::cout << "[PASS] ItemFactory & Straight-Alpha Blending\n";
}

void testSpriteFrameCache() {
  Services::SpriteFrameCache cache(16u);
  Services::SpriteFrame f1{1, 1, std::vector<uint8_t>(8, 1)};
  Services::SpriteFrame f2{1, 1, std::vector<uint8_t>(8, 2)};
  Services::SpriteFrame f3{1, 1, std::vector<uint8_t>(8, 3)};

  (void)cache.insert(1, f1);
  (void)cache.insert(2, f2);
  require(cache.find(1) != nullptr, "Key 1 should be cached and promoted");
  (void)cache.insert(3, f3); // evicts key 2 (LRU)
  require(cache.find(1) != nullptr && cache.find(2) == nullptr &&
              cache.find(3) != nullptr,
          "SpriteFrameCache LRU eviction failed");

  // Negative caching
  (void)cache.insert(99, Services::SpriteFrame{});
  const auto *neg = cache.find(99);
  require(neg != nullptr && neg->empty(), "Negative cache entry missing");

  // Generation invalidation
  cache.ensureGeneration(2);
  require(cache.size() == 0 && cache.generation() == 2,
          "ensureGeneration must clear stale entries");

  std::cout << "[PASS] SpriteFrameCache LRU, negative cache & generation\n";
}

void testUiSpriteFactoryAndFit() {
  using Services::UiSpriteFactory;

  // 8-bit outfit color keys must stay distinct (0 vs 64 vs 128)
  Domain::Outfit o0, o64, o128;
  o0.lookHead = 0;
  o64.lookHead = 64;
  o128.lookHead = 128;
  const uint64_t k0 = UiSpriteFactory::makeOutfitKey(128, o0, 2, 0, 0, false, false, 0);
  const uint64_t k64 = UiSpriteFactory::makeOutfitKey(128, o64, 2, 0, 0, false, false, 0);
  const uint64_t k128 = UiSpriteFactory::makeOutfitKey(128, o128, 2, 0, 0, false, false, 0);
  require(k0 != k64 && k64 != k128 && k0 != k128,
          "Outfit cache keys collided for 8-bit head colors 0/64/128");

  // Item key differs by subtype pattern & frame
  const uint64_t ik0 = UiSpriteFactory::makeItemKey(100, 0, 0, 0, 0);
  const uint64_t ik1 = UiSpriteFactory::makeItemKey(100, 1, 0, 0, 0);
  const uint64_t ikf = UiSpriteFactory::makeItemKey(100, 0, 0, 0, 1);
  require(ik0 != ik1 && ik0 != ikf, "Item cache keys collided");

  MemorySpriteSource src;
  src.addSolid(1, 32, 32, 255, 0, 0, 255); // opaque red
  src.addSolid(2, 32, 32, 0, 255, 0, 255); // opaque green
  src.addSolid(3, 32, 32, 0, 0, 0, 0);     // fully transparent

  // 2x2 item where only (cx=0, cy=0) is occupied -> crops to 32x32
  Domain::ItemType multi;
  multi.width = 2;
  multi.height = 2;
  multi.layers = 1;
  multi.sprite_ids = {1, 0, 0, 0};
  auto cropped = UiSpriteFactory::composeItemFrame(&src, &multi, std::nullopt, 0);
  require(cropped.width == 32 && cropped.height == 32,
          "2x2 item with only one occupied cell should crop to 32x32");

  // 1x1 sprite stays uncropped
  Domain::ItemType single;
  single.width = 1;
  single.height = 1;
  single.sprite_ids = {1};
  auto uncropped = UiSpriteFactory::composeItemFrame(&src, &single, std::nullopt, 0);
  require(uncropped.width == 32 && uncropped.height == 32,
          "1x1 item must remain uncropped");

  // Animated 2x1 item unions cell occupancy across frames so icon does not jump
  Domain::ItemType anim_multi;
  anim_multi.width = 2;
  anim_multi.height = 1;
  anim_multi.frames = 2;
  anim_multi.sprite_ids = {1, 0, 0, 2}; // f0 occupies cx=0, f1 occupies cx=1
  auto af0 = UiSpriteFactory::composeItemFrame(&src, &anim_multi, std::nullopt, 0);
  auto af1 = UiSpriteFactory::composeItemFrame(&src, &anim_multi, std::nullopt, 1);
  require(af0.width == 64 && af1.width == 64,
          "Animated multi-tile icon must union cell occupancy across frames");

  // Fallback to (0,0,0) when requested pattern is empty, and non-zero frame
  Domain::ItemType fb;
  fb.pattern_x = 2;
  fb.frames = 2;
  fb.sprite_ids = {3, 0, 2, 0}; // frame 0 empty, frame 1 px=0 has sprite 2
  auto fbi = UiSpriteFactory::composeItemFrame(&src, &fb, std::nullopt, 0);
  require(!fbi.empty() && fbi.rgba[1] == 255,
          "composeItemFrame should fall back to non-zero frame");

  // Transparent outfit background (alpha == 0, never #303030)
  IO::DatItemFragment outfit_data;
  outfit_data.id = 128;
  outfit_data.width = 2;
  outfit_data.height = 1;
  outfit_data.layers = 1;
  outfit_data.pattern_x = 1;
  outfit_data.sprite_ids = {1, 3};
  auto outfit_2x1 =
      UiSpriteFactory::composeOutfitFrame(&src, &outfit_data, o0, 0, 0, false);
  require(outfit_2x1.width == 64 && outfit_2x1.height == 32 &&
              outfit_2x1.rgba[3] == 0,
          "Empty outfit background pixels must be transparent (alpha==0)");

  // FitSpriteInSlot aspect ratio preservation (2:1 and 1:2)
  const auto fit_wide =
      UI::Utils::FitSpriteInSlot(ImVec2(0, 0), ImVec2(48, 48), 64.0f, 32.0f);
  require(std::abs((fit_wide.max_x - fit_wide.min_x) - 48.0f) < 0.01f &&
              std::abs((fit_wide.max_y - fit_wide.min_y) - 24.0f) < 0.01f,
          "2:1 FitSpriteInSlot must preserve aspect ratio (48x24)");
  const auto fit_tall =
      UI::Utils::FitSpriteInSlot(ImVec2(0, 0), ImVec2(48, 48), 32.0f, 64.0f);
  require(std::abs((fit_tall.max_x - fit_tall.min_x) - 24.0f) < 0.01f &&
              std::abs((fit_tall.max_y - fit_tall.min_y) - 48.0f) < 0.01f,
          "1:2 FitSpriteInSlot must preserve aspect ratio (24x48)");

  std::cout << "[PASS] UiSpriteFactory & FitSpriteInSlot\n";
}

void testMountOffsetXmlAndAppSettingsPersistence() {
  using Services::UiSpriteFactory;
  // 1. UiSpriteFactory::composeOutfitFrame applies OTClient mount offset (+8,+8 relative rider shift)
  MemorySpriteSource src;
  src.addSolid(10, 32, 32, 0, 220, 0, 255);   // mount green
  src.addSolid(11, 32, 32, 255, 0, 255, 255); // rider magenta
  IO::DatItemFragment rider, mount;
  rider.id = 128; rider.pattern_z = 2; rider.has_offset = true; rider.offset_x = 8; rider.offset_y = 8;
  rider.sprite_ids = {0, 11};
  mount.id = 370; mount.pattern_z = 1; mount.has_offset = true; mount.offset_x = 8; mount.offset_y = 8;
  mount.sprite_ids = {10};
  Domain::Outfit mo{.lookType = 128, .lookMount = 370};
  auto comp = UiSpriteFactory::composeOutfitFrame(&src, &rider, mo, 0, 0, false, &mount, 0, false);
  require(comp.width == 40 && comp.height == 40,
          "Mounted 32x32+offset(8,8) composite must expand to 40x40");
  auto px = [&](int x, int y) {
    const size_t i = (static_cast<size_t>(y) * comp.width + x) * 4u;
    return std::tuple<uint8_t, uint8_t, uint8_t>{comp.rgba[i], comp.rgba[i + 1], comp.rgba[i + 2]};
  };
  const auto [mr, mg, mb] = px(2, 2);
  const auto [rr, rg, rb] = px(38, 38);
  require(mr == 0 && mg == 220 && mb == 0, "Mount corner (2,2) must be green");
  require(rr == 255 && rg == 0 && rb == 255, "Rider corner (38,38) must be shifted (+8,+8) magenta");

  // 2. MountXmlReader deduplication, sorting, bundled catalog & ClientDataService lookup
  const auto tmp_dir = std::filesystem::temp_directory_path();
  const auto tmp_xml = tmp_dir / "tme_mounts_test.xml";
  {
    std::ofstream out(tmp_xml);
    out << R"(<?xml version="1.0" encoding="UTF-8"?>
<mounts>
  <mount id="2" clientid="370" name="War Bear"/>
  <mount id="1" clientid="368" name="Widow Queen"/>
  <mount id="3" clientid="370" name="Duplicate Bear"/>
</mounts>
)";
  }
  Services::ClientDataService cd;
  require(cd.loadMountData(tmp_xml), "ClientDataService::loadMountData failed");
  std::filesystem::remove(tmp_xml);
  require(cd.getMounts().size() == 2 && cd.getMounts()[0].client_id == 368 &&
              cd.getMounts()[1].client_id == 370 && cd.getMountByClientId(370)->name == "War Bear",
          "MountXmlReader must deduplicate keeping first and sort by clientid");
  for (const auto &cand : {std::filesystem::path("../data/mounts.xml"),
                           std::filesystem::path("data/mounts.xml")}) {
    if (std::filesystem::exists(cand)) {
      const auto bundled = IO::MountXmlReader::read(cand);
      require(bundled.success && bundled.mounts.size() >= 100 &&
                  bundled.mounts.front().client_id == 368,
              "Bundled data/mounts.xml failed validation");
      break;
    }
  }

  // 3. AppSettings TOML round-trip persistence for preview outfit/nickname/speed
  const auto tmp_toml = tmp_dir / "tme_preview_profile_test.toml";
  std::filesystem::remove(tmp_toml);
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tmp_toml);
    Services::AppSettings app;
    app.previewOutfit = {.lookType = 146, .lookItem = 0, .lookHead = 11, .lookBody = 22,
                         .lookLegs = 33, .lookFeet = 44, .lookAddons = 3, .lookMount = 370,
                         .lookMountHead = 5, .lookMountBody = 6, .lookMountLegs = 7, .lookMountFeet = 8};
    app.previewNickname = "Knight Tester";
    app.previewSpeed = 418;
    app.previewShowNameplate = false;
    app.previewShowBars = false;
    app.previewFloorFadeMs = 320;
    app.previewUndergroundShadePercent = 75;
    app.saveToConfig(cfg);
    require(cfg.save(), "ConfigService::save failed");
  }
  {
    Services::ConfigService cfg2;
    cfg2.setConfigPath(tmp_toml);
    require(cfg2.load(), "ConfigService::load failed");
    Services::AppSettings loaded;
    loaded.loadFromConfig(cfg2);
    require(loaded.previewOutfit.lookType == 146 && loaded.previewOutfit.lookHead == 11 &&
                loaded.previewOutfit.lookBody == 22 && loaded.previewOutfit.lookLegs == 33 &&
                loaded.previewOutfit.lookFeet == 44 && loaded.previewOutfit.lookAddons == 3 &&
                loaded.previewOutfit.lookMount == 370 && loaded.previewOutfit.lookMountHead == 5 &&
                loaded.previewOutfit.lookMountBody == 6 && loaded.previewOutfit.lookMountLegs == 7 &&
                loaded.previewOutfit.lookMountFeet == 8 &&
                loaded.previewNickname == "Knight Tester" && loaded.previewSpeed == 418 &&
                !loaded.previewShowNameplate && !loaded.previewShowBars &&
                loaded.previewFloorFadeMs == 320 && loaded.previewUndergroundShadePercent == 75,
            "AppSettings preview profile TOML round-trip mismatch");
  }
  std::filesystem::remove(tmp_toml);
  std::cout << "[PASS] Mount offset composite, MountXmlReader & AppSettings persistence\n";
}

void testRasterizerSprSeamsAndStoragePaths() {
  // 1) ItemSpriteRasterizer: uses loadDecodedSpriteUncached, keeps 2x2 uncropped, falls back to (0,0)
  struct CountingSpriteSource final : public IO::ISpriteSource {
    std::unordered_map<uint32_t, IO::DecodedSprite> sprites;
    size_t cached_calls = 0;
    size_t uncached_calls = 0;
    uint32_t getSpriteCount() const override { return 10u; }
    uint32_t getSignature() const override { return 0u; }
    bool isTransparent() const override { return true; }
    std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override { return {32u, 32u}; }
    std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
      ++cached_calls;
      const auto it = sprites.find(id);
      return it == sprites.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
    }
    std::optional<IO::DecodedSprite> loadDecodedSpriteUncached(uint32_t id) override {
      ++uncached_calls;
      const auto it = sprites.find(id);
      return it == sprites.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
    }
  };
  CountingSpriteSource src;
  IO::DecodedSprite red{32u, 32u, std::vector<uint8_t>(32u * 32u * 4u, 0u)};
  for (size_t i = 0; i < red.rgba_data.size(); i += 4u) {
    red.rgba_data[i] = 200u;
    red.rgba_data[i + 3u] = 255u;
  }
  src.sprites[1] = red;

  Domain::ItemType multi;
  multi.width = 2;
  multi.height = 2;
  multi.sprite_ids = {1, 0, 0, 0};
  const auto uncropped = Services::Visual::rasterizeItemSprite(multi, src);
  require(uncropped.has_value() && uncropped->valid() &&
              uncropped->width == 64u && uncropped->height == 64u,
          "ItemSpriteRasterizer must keep uncropped 64x64 bounds by default");
  require(src.cached_calls == 0u && src.uncached_calls == 1u,
          "ItemSpriteRasterizer must use loadDecodedSpriteUncached by default");

  Domain::ItemType hang;
  hang.flags = Domain::ItemFlag::IsHangable;
  hang.pattern_x = 2;
  hang.sprite_ids = {1, 0}; // UI pattern selects px=1 (empty) -> must fall back to (0,0)
  const auto fb = Services::Visual::rasterizeItemSprite(hang, src);
  require(fb.has_value() && fb->valid() && fb->rgba[0] == 200u && fb->rgba[3] == 255u,
          "ItemSpriteRasterizer must fall back to (0,0) when UI pattern is empty");

  // Wave 4-D: Strict FluidMapping propagation in UiSpriteFactory, ItemSpriteRasterizer, SpriteGeometry
  auto makeColorSprite = [](uint8_t r, uint8_t g, uint8_t b) {
    IO::DecodedSprite s;
    s.width = 32;
    s.height = 32;
    s.rgba_data.assign(32u * 32u * 4u, 0u);
    for (size_t i = 0; i < s.rgba_data.size(); i += 4u) {
      s.rgba_data[i] = r;
      s.rgba_data[i + 1u] = g;
      s.rgba_data[i + 2u] = b;
      s.rgba_data[i + 3u] = 255u;
    }
    return s;
  };
  src.sprites[10] = makeColorSprite(220u, 20u, 20u);  // pattern 2 = Blood (red)
  src.sprites[11] = makeColorSprite(150u, 30u, 220u); // pattern 7 = Wine (purple)
  Domain::ItemType dialect_fluid;
  dialect_fluid.server_id = 2006;
  dialect_fluid.group = Domain::ItemGroup::Fluid;
  dialect_fluid.pattern_x = 4;
  dialect_fluid.pattern_y = 2;
  dialect_fluid.sprite_ids = {1, 1, 10, 1, 1, 1, 1, 11}; // idx 2 -> spr 10, idx 7 -> spr 11

  // Subtype 2: TFS = Blood (pattern 2 -> red), Canary = Wine (pattern 7 -> purple)
  const auto tfs_frame = Services::UiSpriteFactory::composeItemFrame(
      &src, &dialect_fluid, uint16_t{2}, 0, Domain::FluidMapping::Tfs);
  const auto canary_frame = Services::UiSpriteFactory::composeItemFrame(
      &src, &dialect_fluid, uint16_t{2}, 0, Domain::FluidMapping::Canary);
  require(!tfs_frame.empty() && !canary_frame.empty() &&
              tfs_frame.rgba[0] == 220u && canary_frame.rgba[0] == 150u &&
              canary_frame.rgba[2] == 220u,
          "UiSpriteFactory::composeItemFrame must respect explicit FluidMapping dialect");

  const auto tfs_rast = Services::Visual::rasterizeItemSprite(
      dialect_fluid, src,
      Services::Visual::ItemRasterizeOptions{
          .subtype = uint16_t{2},
          .fluid_mapping = Domain::FluidMapping::Tfs});
  const auto canary_rast = Services::Visual::rasterizeItemSprite(
      dialect_fluid, src,
      Services::Visual::ItemRasterizeOptions{
          .subtype = uint16_t{2},
          .fluid_mapping = Domain::FluidMapping::Canary});
  require(tfs_rast && canary_rast &&
              tfs_rast->rgba[0] == 220u && canary_rast->rgba[2] == 220u,
          "ItemSpriteRasterizer must respect ItemRasterizeOptions::fluid_mapping");

  std::vector<Rendering::SpritePartRect> geom_parts;
  Rendering::ItemPartGeometryParams gparams{};
  gparams.has_subtype = true;
  gparams.subtype = 2u;
  gparams.fluid_mapping = Domain::FluidMapping::Tfs;
  Rendering::computeItemPartRects(dialect_fluid, gparams, {}, geom_parts);
  require(geom_parts.size() == 1u && geom_parts[0].spriteId == 10u,
          "SpriteGeometry TFS subtype 2 must resolve Blood sprite 10");
  gparams.fluid_mapping = Domain::FluidMapping::Canary;
  Rendering::computeItemPartRects(dialect_fluid, gparams, {}, geom_parts);
  require(geom_parts.size() == 1u && geom_parts[0].spriteId == 11u,
          "SpriteGeometry Canary subtype 2 must resolve Wine sprite 11");

  // 2) SprReader uncached read, content fingerprint, and thread-local reader
  TestHarness::ScopedTempDir tmp("tme_spr_seams");
  const auto spr_path = tmp.path / "test.spr";
  {
    std::vector<uint8_t> bytes;
    auto pushU16 = [&](uint16_t v) {
      bytes.push_back(static_cast<uint8_t>(v & 0xFFu));
      bytes.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    };
    auto pushU32 = [&](uint32_t v) {
      for (int s = 0; s < 32; s += 8) bytes.push_back(static_cast<uint8_t>((v >> s) & 0xFFu));
    };
    pushU32(0x11223344u); // signature
    pushU32(2u);          // extended sprite_count = 2
    const uint32_t off1 = 8u + 2u * 4u;
    pushU32(off1);
    pushU32(0u);          // sprite 2 empty
    // Sprite 1 header: 3-byte pink key + uint16 compressed_len (2+2+4=8) + 1 colored RGBA pixel
    bytes.push_back(255u); bytes.push_back(0u); bytes.push_back(255u);
    pushU16(8u);
    pushU16(0u);          // 0 transparent pixels
    pushU16(1u);          // 1 colored pixel
    bytes.push_back(12u); bytes.push_back(34u); bytes.push_back(56u); bytes.push_back(200u);
    std::ofstream out(spr_path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  }
  IO::SprReader spr;
  const auto open_res = spr.open(spr_path, 0x11223344u, true, true);
  require(open_res.success, "Synthetic SprReader::open failed: " + open_res.error);
  const uint64_t fp_trans = spr.getContentFingerprint();
  require(fp_trans != 0u, "SprReader content fingerprint must be non-zero");
  const auto uncached_s1 = spr.loadDecodedSpriteUncached(1u);
  require(uncached_s1.has_value() && uncached_s1->valid() &&
              uncached_s1->rgba_data[0] == 12u && uncached_s1->rgba_data[1] == 34u &&
              uncached_s1->rgba_data[2] == 56u && uncached_s1->rgba_data[3] == 200u,
          "SprReader::loadDecodedSpriteUncached pixel mismatch");
  auto tl = spr.createThreadLocalReader();
  require(tl != nullptr && tl->getContentFingerprint() == fp_trans,
          "SprReader::createThreadLocalReader failed");
  const auto tl_s1 = tl->loadDecodedSpriteUncached(1u);
  require(tl_s1.has_value() && tl_s1->rgba_data == uncached_s1->rgba_data,
          "SprThreadLocalReader must decode identically to SprReader");
  spr.setTransparent(false);
  require(spr.getContentFingerprint() != fp_trans,
          "SprReader content fingerprint must reflect transparency change");

  // 3) StoragePaths + ReplaceTypes contract smoke check
  const Services::StoragePaths storage_paths;
  require(storage_paths.getReplaceRulesTomlPath().filename() == "replace_rules.toml",
          "getReplaceRulesTomlPath filename mismatch");
  const auto cache_dir = storage_paths.getVisualSimilarityCacheDir();
  require(cache_dir.filename() == "visual_similarity_cache" &&
              cache_dir.parent_path().filename() == "data",
          "getVisualSimilarityCacheDir must resolve to <exe_dir>/data/visual_similarity_cache");
  Domain::Replace::VisualIndexEntrySnapshot snap;
  require(snap.canonical_mask_32x32.size() == 16u && snap.oklab_bins.size() == 24u,
          "VisualIndexEntrySnapshot dimensions mismatch");
  std::cout << "[PASS] ItemSpriteRasterizer, SprReader seams & StoragePaths\n";
}

void testBrushPreviewFallbackLabelsHeadless() {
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
  struct SymbolicStubBrush final : public Brushes::IBrush {
    std::string name = "SymbolicStub";
    const std::string &getName() const override { return name; }
    Brushes::BrushType getType() const override {
      return Brushes::BrushType::Eraser;
    }
    uint32_t getLookId() const override { return 0u; }
    Brushes::BrushPreviewDescriptor getPreviewDescriptor() const override {
      return Brushes::BrushPreviewDescriptor::symbolic(
          Brushes::BrushType::Eraser, "Erase");
    }
    bool draw(Domain::ChunkedMap &, Domain::Tile *,
              const Brushes::DrawContext &) override {
      return false;
    }
    bool undraw(Domain::ChunkedMap &, Domain::Tile *) override { return false; }
  };

  auto src = std::make_shared<MemorySpriteSource>();
  src->addSolid(1u, 32u, 32u, 255u, 0u, 0u, 255u);
  Services::SpriteManager headless_sm(src, false);

  Domain::ItemType item;
  item.server_id = 100u;
  item.client_id = 100u;
  item.sprite_ids = {1u};
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({item});

  Brushes::RawBrush raw(100u, cd.getItemTypeByServerId(100u));
  const auto raw_prev =
      UI::Utils::ResolveBrushPreview(&raw, &cd, &headless_sm);
  require(raw_prev.texture == nullptr && !raw_prev.fallbackLabel.empty(),
          "Null item preview texture must populate fallbackLabel");

  Brushes::CreatureBrush creature("Orc", Domain::Outfit{.lookType = 128u},
                                  false);
  const auto creature_prev =
      UI::Utils::ResolveBrushPreview(&creature, &cd, &headless_sm);
  require(creature_prev.texture == nullptr &&
              creature_prev.fallbackLabel == "Orc",
          "Null creature preview texture must populate fallbackLabel");

  ClientSpriteStubBrush sprite_stub;
  const auto sprite_prev_null =
      UI::Utils::ResolveBrushPreview(&sprite_stub, &cd, nullptr);
  require(sprite_prev_null.texture == nullptr &&
              sprite_prev_null.fallbackLabel == "StubSprite",
          "ClientSprite preview with null SpriteManager must populate fallbackLabel");
  const auto sprite_prev_invalid =
      UI::Utils::ResolveBrushPreview(&sprite_stub, &cd, &headless_sm);
  require(sprite_prev_invalid.texture != nullptr &&
              !sprite_prev_invalid.texture->isValid() &&
              sprite_prev_invalid.fallbackLabel == "StubSprite",
          "ClientSprite preview with invalid headless texture must populate fallbackLabel");

  SymbolicStubBrush symbolic;
  const auto sym_prev =
      UI::Utils::ResolveBrushPreview(&symbolic, &cd, &headless_sm);
  require(sym_prev.texture == nullptr && sym_prev.fallbackLabel == "Erase",
          "Symbolic brush preview must populate fallbackLabel");

  std::cout << "[PASS] BrushPreviewResolver fallbackLabel (headless null/invalid textures)\n";
}

} // namespace

TME_TEST_MAIN(UiSpriteFactoryTests) {
  try {
    testFluidAndPatterns();
    testItemFactoryAndBlending();
    testSpriteFrameCache();
    testUiSpriteFactoryAndFit();
    testMountOffsetXmlAndAppSettingsPersistence();
    testRasterizerSprSeamsAndStoragePaths();
    testBrushPreviewFallbackLabelsHeadless();
    std::cout << "ALL UiSpriteFactoryTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
