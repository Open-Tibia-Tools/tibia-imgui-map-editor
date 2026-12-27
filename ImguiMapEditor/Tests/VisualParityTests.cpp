#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Application/Selection/TilePartCollector.h"
#include "Rendering/Passes/IngamePreviewTileStack.h"
#include "Rendering/Tile/PodiumRenderer.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ClientDataService.h"
#include "Utils/PatternCalculator.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testCanary12PatternFluidSlots() {
  using Domain::FluidMapping;
  using Domain::serverFluidToSpritePatternForSlots;
  namespace Seq = Domain::SequentialFluids;

  // 12-pattern (4x3) Canary/Crystal fluid sheets:
  // 0..7 classic, 8=Ink(18), 9=Chocolate(20), 10=Candy(19), 11=blank (never returned)
  for (uint16_t id = 0; id < 64; ++id) {
    const uint8_t slot12 = serverFluidToSpritePatternForSlots(id, 12u, FluidMapping::Canary);
    require(slot12 <= 10u, "Canary 12-pattern fluid must never select blank slot 11");
    const uint8_t slot8 = serverFluidToSpritePatternForSlots(id, 8u, FluidMapping::Canary);
    require(slot8 <= 7u, "Canary 8-pattern fluid must stay in 0..7");
  }

  require(serverFluidToSpritePatternForSlots(Seq::kInk, 12u, FluidMapping::Canary) == 8u,
          "Canary 12-slot Ink (18) must map to slot 8");
  require(serverFluidToSpritePatternForSlots(Seq::kChocolate, 12u, FluidMapping::Canary) == 9u,
          "Canary 12-slot Chocolate (20) must map to slot 9");
  require(serverFluidToSpritePatternForSlots(Seq::kCandy, 12u, FluidMapping::Canary) == 10u,
          "Canary 12-slot Candy (19) must map to slot 10");
  // Wraparound 21+
  require(serverFluidToSpritePatternForSlots(21u + Seq::kInk, 12u, FluidMapping::Canary) == 8u,
          "Canary 12-slot wrapped Ink (39) must map to slot 8");
  require(serverFluidToSpritePatternForSlots(21u + Seq::kCandy, 12u, FluidMapping::Canary) == 10u,
          "Canary 12-slot wrapped Candy (40) must map to slot 10");
  require(serverFluidToSpritePatternForSlots(21u + Seq::kChocolate, 12u, FluidMapping::Canary) == 9u,
          "Canary 12-slot wrapped Chocolate (41) must map to slot 9");

  // 8-pattern OTB clients preserve 0..7 fallback
  require(serverFluidToSpritePatternForSlots(Seq::kInk, 8u, FluidMapping::Canary) == 0u,
          "Canary 8-slot Ink -> 0");
  require(serverFluidToSpritePatternForSlots(Seq::kCandy, 8u, FluidMapping::Canary) == 2u,
          "Canary 8-slot Candy -> 2");
  require(serverFluidToSpritePatternForSlots(Seq::kChocolate, 8u, FluidMapping::Canary) == 3u,
          "Canary 8-slot Chocolate -> 3");

  // TFS LIQUID_INK (8) uses slot 8 on 4x3 sheets, slot 0 on 4x2 sheets
  require(serverFluidToSpritePatternForSlots(Domain::LIQUID_INK, 12u, FluidMapping::Tfs) == 8u,
          "TFS 12-slot Ink (8) -> 8");
  require(serverFluidToSpritePatternForSlots(Domain::LIQUID_INK, 8u, FluidMapping::Tfs) == 0u,
          "TFS 8-slot Ink (8) -> 0");

  // SRV stays strictly in 0..7 even on 12-slot sheets
  require(serverFluidToSpritePatternForSlots(Seq::kWine, 12u, FluidMapping::Srv) == 7u &&
              serverFluidToSpritePatternForSlots(18u, 12u, FluidMapping::Srv) == 0u,
          "SRV fluid mapping must stay sequential 0..12, >=13 -> 0");

  std::cout << "[PASS] 12-pattern Canary/Crystal fluid slot mapping (P0-07)\n";
}

void testPodiumLookTypeExAndDefaults() {
  using Rendering::PodiumRenderer;

  Services::ClientDataService cd;
  Domain::ItemType head_raw{};
  head_raw.server_id = 35105;
  head_raw.client_id = 35105;
  head_raw.sprite_ids = {101};

  Domain::ItemType head_remapped{};
  head_remapped.server_id = 39003;
  head_remapped.client_id = 39003;
  head_remapped.sprite_ids = {102};

  Domain::ItemType trophy{};
  trophy.server_id = 2160;
  trophy.client_id = 2160;
  trophy.sprite_ids = {103};

  cd.getItemTypes() = {head_raw, head_remapped, trophy};
  cd.rebuildItemIndexes();

  Domain::RenderParityFlags canary_flags{};
  canary_flags.default_podium_direction = 2u; // South
  canary_flags.remap_tantugly_podium_ex = true;

  Domain::RenderParityFlags tfs_flags{};
  tfs_flags.default_podium_direction = 0u; // North
  tfs_flags.remap_tantugly_podium_ex = false;

  // look_type == 0 && look_type_ex == 35105 -> remaps to 39003 on Canary, stays 35105 on TFS
  Domain::PodiumData pod{};
  pod.show_outfit = true;
  pod.look_type = 0u;
  pod.look_type_ex = 35105u;
  require(PodiumRenderer::resolveEffectiveLookTypeEx(pod, canary_flags) == 39003u,
          "Canary Tantugly podium remap 35105 -> 39003 failed");
  require(PodiumRenderer::resolveEffectiveLookTypeEx(pod, tfs_flags) == 35105u,
          "TFS podium must not remap 35105");
  const auto *resolved_canary =
      PodiumRenderer::resolveDisplayItemType(pod, &cd, canary_flags);
  const auto *resolved_tfs =
      PodiumRenderer::resolveDisplayItemType(pod, &cd, tfs_flags);
  require(resolved_canary && resolved_canary->server_id == 39003u,
          "Canary resolveDisplayItemType must resolve 39003");
  require(resolved_tfs && resolved_tfs->server_id == 35105u,
          "TFS resolveDisplayItemType must resolve 35105");

  // look_type != 0 takes priority over look_type_ex
  pod.look_type = 128u;
  require(PodiumRenderer::resolveEffectiveLookTypeEx(pod, canary_flags) == 0u,
          "Non-zero look_type must suppress look_type_ex");

  // show_outfit == false suppresses look_type_ex
  pod.look_type = 0u;
  pod.show_outfit = false;
  require(PodiumRenderer::resolveEffectiveLookTypeEx(pod, canary_flags) == 0u,
          "show_outfit=false must suppress look_type_ex");

  // Direction resolution: explicit 0..3 preserved, unset (>3) falls back to default_podium_direction
  Domain::PodiumData dir_pod{};
  dir_pod.direction = 0u; // explicit North
  require(PodiumRenderer::resolveEffectiveDirection(dir_pod, canary_flags) == 0u,
          "Explicit direction=0 (North) must be preserved on Canary");
  dir_pod.direction = 0xFFu; // unset
  require(PodiumRenderer::resolveEffectiveDirection(dir_pod, canary_flags) == 2u,
          "Unset direction must default to South (2) on Canary");
  require(PodiumRenderer::resolveEffectiveDirection(dir_pod, tfs_flags) == 0u,
          "Unset direction must default to North (0) on TFS");

  // Strict ID-space lookup: OTB/SRV must NEVER fall back across server->client
  // ID spaces on collision, and Canary/Protobuf resolves strictly by client ID.
  Services::ClientDataService collision_cd;
  Domain::ItemType coin_otb{};
  coin_otb.server_id = 2160;
  coin_otb.client_id = 3043;
  coin_otb.sprite_ids = {201};

  Domain::ItemType shield_otb{};
  shield_otb.server_id = 3044;
  shield_otb.client_id = 2160;
  shield_otb.sprite_ids = {202};

  collision_cd.getItemTypes() = {coin_otb, shield_otb};
  collision_cd.rebuildItemIndexes();

  Domain::PodiumData col_pod{};
  col_pod.show_outfit = true;
  col_pod.look_type = 0u;

  // TFS/OTB: 3043 only exists as coin_otb.client_id -> must return nullptr!
  col_pod.look_type_ex = 3043u;
  require(PodiumRenderer::resolveDisplayItemType(col_pod, &collision_cd,
                                                 tfs_flags) == nullptr,
          "OTB podium LookTypeEx must not cross-fallback to client_id 3043");
  // TFS/OTB: 2160 resolves strictly to server_id 2160 (coin_otb), not client_id 2160
  col_pod.look_type_ex = 2160u;
  const auto *otb_hit = PodiumRenderer::resolveDisplayItemType(
      col_pod, &collision_cd, tfs_flags);
  require(otb_hit && otb_hit->server_id == 2160u && otb_hit->client_id == 3043u,
          "OTB podium LookTypeEx=2160 must resolve strictly by server_id");

  // Canary: LookTypeEx is client appearance ID -> 3043 resolves coin_otb,
  // 2160 resolves shield_otb, and server-only 3044 returns nullptr!
  col_pod.look_type_ex = 3043u;
  const auto *can_3043 = PodiumRenderer::resolveDisplayItemType(
      col_pod, &collision_cd, canary_flags);
  require(can_3043 && can_3043->server_id == 2160u &&
              can_3043->client_id == 3043u,
          "Canary podium LookTypeEx=3043 must resolve strictly by client_id");
  col_pod.look_type_ex = 2160u;
  const auto *can_2160 = PodiumRenderer::resolveDisplayItemType(
      col_pod, &collision_cd, canary_flags);
  require(can_2160 && can_2160->server_id == 3044u &&
              can_2160->client_id == 2160u,
          "Canary podium LookTypeEx=2160 must resolve strictly by client_id");
  col_pod.look_type_ex = 3044u;
  require(PodiumRenderer::resolveDisplayItemType(col_pod, &collision_cd,
                                                 canary_flags) == nullptr,
          "Canary podium LookTypeEx must not cross-fallback to server_id 3044");

  std::cout << "[PASS] PodiumRenderer look_type_ex, strict ID lookup, Tantugly remap & direction defaults\n";
}

void testWallHookFallbackParameter() {
  Services::ClientDataService cd;
  cd.registerWallHookFallback(1050u, 1u); // south fallback

  Domain::ItemType wall_no_dat_hook{};
  wall_no_dat_hook.server_id = 1050u;
  wall_no_dat_hook.client_id = 1050u;

  Domain::ItemType wall_with_dat_east{};
  wall_with_dat_east.server_id = 1051u;
  wall_with_dat_east.client_id = 1051u;
  wall_with_dat_east.flags = Domain::ItemFlag::HookEast;

  // Main canvas default: allow_wall_fallback = true -> picks up fallback south
  Rendering::ResolvedTileHooks h_allow;
  h_allow.accumulate(&wall_no_dat_hook, 1050u, &cd, true);
  h_allow.finalize(true);
  require(h_allow.hook_south && !h_allow.hook_east,
          "allow_wall_fallback=true must apply walls.xml fallback");

  // IngamePreview / disabled toggle: allow_wall_fallback = false -> ignores walls.xml fallback
  Rendering::ResolvedTileHooks h_disallow;
  h_disallow.accumulate(&wall_no_dat_hook, 1050u, &cd, false);
  h_disallow.finalize(false);
  require(!h_disallow.hook_south && !h_disallow.hook_east,
          "P1-27: allow_wall_fallback=false must ignore walls.xml fallback");

  // Explicit DAT hooks STILL apply when allow_wall_fallback = false
  h_disallow.accumulate(&wall_with_dat_east, 1051u, &cd, false);
  h_disallow.finalize(false);
  require(!h_disallow.hook_south && h_disallow.hook_east,
          "Explicit DAT HookEast must remain active when allow_wall_fallback=false");

  std::cout << "[PASS] ResolvedTileHooks allow_wall_fallback toggle (P1-27)\n";
}

void testIngamePreviewStackCapAndQuirks() {
  using namespace Rendering;

  Domain::ItemType ground_t{};
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground; ground_t.sprite_ids = {1};

  Domain::ItemType border_a{};
  border_a.server_id = 201; border_a.client_id = 201;
  border_a.flags = Domain::ItemFlag::AlwaysOnBottom;
  border_a.always_on_top_order = 1; border_a.sprite_ids = {2};

  Domain::ItemType wall_a{};
  wall_a.server_id = 301; wall_a.client_id = 301;
  wall_a.flags = Domain::ItemFlag::AlwaysOnBottom;
  wall_a.always_on_top_order = 2; wall_a.sprite_ids = {3};

  Domain::ItemType wall_b = wall_a;
  wall_b.server_id = 302; wall_b.client_id = 302;

  Domain::ItemType on_top_t{};
  on_top_t.server_id = 401; on_top_t.client_id = 401;
  on_top_t.flags = Domain::ItemFlag::OnTop; on_top_t.sprite_ids = {4};

  Domain::ItemType common_t{};
  common_t.server_id = 500; common_t.client_id = 500;
  common_t.flags = Domain::ItemFlag::HasElevation;
  common_t.elevation = 8; common_t.sprite_ids = {5};

  Domain::ItemType dep_t = common_t;
  dep_t.server_id = 600; dep_t.client_id = 600;
  dep_t.group = Domain::ItemGroup::Deprecated;

  Domain::ItemType zero_cid_t = common_t;
  zero_cid_t.server_id = 601; zero_cid_t.client_id = 0;

  auto always_flat = [](const Domain::ItemType *t) {
    return t && (t->isGround() || t->always_on_top_order == 1);
  };
  auto never_multi = [](const Domain::ItemType *) { return false; };

  // 1. P0-18: 1 ground + 3 topItems + 8 common items = 12 things -> keeps top 6 common items
  {
    Domain::Tile tile(Domain::Position{10, 10, 7});
    tile.emplaceGround(100, &ground_t);
    auto add = [&](uint32_t sid, const Domain::ItemType *t) {
      auto it = std::make_unique<Domain::Item>(sid);
      it->setType(t);
      tile.addItem(std::move(it));
    };
    add(201, &border_a);
    add(301, &wall_a);
    add(401, &on_top_t);
    for (uint32_t i = 0; i < 8; ++i) {
      add(500 + i, &common_t);
    }

    std::vector<ItemRenderer::RenderItem> bot, com, top;
    Domain::RenderParityFlags tfs{};
    const auto out = collectPreviewTileStack(
        tile, nullptr, nullptr, tfs, true, false,
        always_flat, never_multi, bot, com, top);
    require(out.ground != nullptr, "Ground must be present");
    require(bot.size() == 1u && top.size() == 1u, "Top items must stay intact");
    require(com.size() == 6u,
            "P0-18: 1 ground + 3 top + 8 common must keep only top 6 common items");
    require(com.front().item->getServerId() == 502u &&
                com.back().item->getServerId() == 507u,
            "P0-18: Bottom-most 2 common items (500, 501) must be dropped");
  }

  // 2. P0-18 Canary 10th-slot reservation vs TFS creature behavior (ground + 9 topItems + creature)
  {
    Domain::Tile tile(Domain::Position{11, 10, 7});
    tile.emplaceGround(100, &ground_t);
    for (int i = 0; i < 9; ++i) {
      auto w = std::make_unique<Domain::Item>(301);
      w->setType(&wall_a);
      tile.addItem(std::move(w));
    }
    tile.setCreature(std::make_unique<Domain::Creature>("Orc", 60, 2, false));

    Domain::RenderParityFlags canary{};
    canary.stack_quirks = Domain::StackOrderQuirks::ReserveLocalPlayerSlot;

    // Non-player tile on Canary: 1 ground + 9 walls = 10 -> map creature hidden!
    std::vector<ItemRenderer::RenderItem> bot, com, top;
    auto out_non_player = collectPreviewTileStack(
        tile, nullptr, nullptr, canary, true, false,
        [](const Domain::ItemType *) { return false; }, never_multi, bot, com, top);
    require(bot.size() == 9u && !out_non_player.draw_map_creature,
            "Canary non-player tile at 10 things must hide map creature");

    // Player tile on Canary: caps topItems at 8 (count=9) to reserve 10th slot for local player!
    bot.clear(); com.clear(); top.clear();
    auto out_player = collectPreviewTileStack(
        tile, nullptr, nullptr, canary, true, true,
        [](const Domain::ItemType *) { return false; }, never_multi, bot, com, top);
    require(bot.size() == 8u && !out_player.draw_map_creature,
            "Canary player tile must cap topItems at 8 (reserving slot 10 for local player)");

    // TFS (!ReserveLocalPlayerSlot): still draws map creature even when topItems hit 10!
    Domain::RenderParityFlags tfs{};
    bot.clear(); com.clear(); top.clear();
    auto out_tfs = collectPreviewTileStack(
        tile, nullptr, nullptr, tfs, true, false,
        [](const Domain::ItemType *) { return false; }, never_multi, bot, com, top);
    require(bot.size() == 9u && out_tfs.draw_map_creature,
            "TFS tile at 10 topItems must still render map creature");
  }

  // 3. P1-01 (LifoEqualTopOrderHint) + P1-03 (order 1 before order 2) + P0-15 + P1-28
  {
    Domain::Tile tile(Domain::Position{12, 10, 7});
    auto add = [&](uint32_t sid, const Domain::ItemType *t) {
      auto it = std::make_unique<Domain::Item>(sid);
      it->setType(t);
      tile.addItem(std::move(it));
    };
    // Inverted order in tile.items_: wall_a (2), wall_b (2), border_a (1), deprecated, zero_cid
    add(301, &wall_a);
    add(302, &wall_b);
    add(201, &border_a);
    add(600, &dep_t);
    add(601, &zero_cid_t);

    Domain::RenderParityFlags normal{};
    normal.disallow_deprecated_items = true;
    normal.skip_zero_client_id = true;
    std::vector<ItemRenderer::RenderItem> bot, com, top;
    (void)collectPreviewTileStack(
        tile, nullptr, nullptr, normal, true, false,
        [](const Domain::ItemType *) { return false; }, never_multi, bot, com, top);
    require(bot.size() == 3u && bot[0].item->getServerId() == 201u &&
                bot[1].item->getServerId() == 301u &&
                bot[2].item->getServerId() == 302u,
            "P1-03: order 1 (201) must precede order 2 (301, 302) regardless of tile.items_ order");
    require(com.empty(),
            "P0-15 & P1-28: deprecated and zero-client-id items must be skipped in preview");

    Domain::RenderParityFlags lifo = normal;
    lifo.stack_quirks = Domain::StackOrderQuirks::LifoEqualTopOrderHint;
    bot.clear(); com.clear(); top.clear();
    (void)collectPreviewTileStack(
        tile, nullptr, nullptr, lifo, true, false,
        [](const Domain::ItemType *) { return false; }, never_multi, bot, com, top);
    require(bot.size() == 3u && bot[0].item->getServerId() == 201u &&
                bot[1].item->getServerId() == 302u &&
                bot[2].item->getServerId() == 301u,
            "P1-01: LifoEqualTopOrderHint must reverse equal-order walls (302 before 301) while keeping order 1 first");
  }

  std::cout << "[PASS] IngamePreviewTileStack 10-thing cap, Canary reservation, LIFO & filters\n";
}

void testMixedSizeSpriteOcclusionScan() {
  // P2-02: first non-zero sprite is 32x32, second is 64x64 -> must classify as multi-tile!
  auto resolver_fn = [](uint32_t sid, const void *) -> std::pair<uint16_t, uint16_t> {
    if (sid == 2u) return {64u, 64u};
    return {32u, 32u};
  };
  Rendering::SpriteDimensionsResolver dims{resolver_fn, nullptr};

  Domain::ItemType mixed{};
  mixed.server_id = 9001;
  mixed.client_id = 9001;
  mixed.width = 1;
  mixed.height = 1;
  mixed.flags = Domain::ItemFlag::Unpassable;
  mixed.sprite_ids = {1u, 2u}; // 32x32 first, 64x64 second

  require(AppLogic::TilePartCollector::isBlockingMultiTileCommon(&mixed, dims),
          "P2-02: TilePartCollector must scan all non-zero sprite_ids for >32px dimensions");

  Domain::ItemType small_only = mixed;
  small_only.sprite_ids = {1u, 3u};
  require(!AppLogic::TilePartCollector::isBlockingMultiTileCommon(&small_only, dims),
          "32x32-only item must not classify as blocking multi-tile common");

  std::cout << "[PASS] Mixed-size sprite_ids occlusion scan (P2-02)\n";
}

} // namespace

int main() {
  try {
    testCanary12PatternFluidSlots();
    testPodiumLookTypeExAndDefaults();
    testWallHookFallbackParameter();
    testIngamePreviewStackCapAndQuirks();
    testMixedSizeSpriteOcclusionScan();
    std::cout << "ALL VisualParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "VisualParityTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
