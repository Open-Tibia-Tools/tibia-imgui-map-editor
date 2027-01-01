#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/PatternCalculator.h"
#include "Domain/Tile.h"
#include "Rendering/Selection/TilePartCollector.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Rendering/Passes/IngamePreviewTileStack.h"
#include "Rendering/Tile/PodiumRenderer.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ClientDataService.h"
#include "Tests/TestEntry.h"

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

  // P1-11: TFS has no Ink fluid (fluidMap[8 & 7] == CLIENTFLUID_EMPTY == 0)
  require(serverFluidToSpritePatternForSlots(Domain::LIQUID_INK, 12u, FluidMapping::Tfs) == 0u,
          "P1-11: TFS 12-slot fluid 8 must map to 0 (empty)");
  require(serverFluidToSpritePatternForSlots(Domain::LIQUID_INK, 8u, FluidMapping::Tfs) == 0u,
          "TFS 8-slot fluid 8 -> 0");

  // SRV stays strictly in 0..7 even on 12-slot sheets
  require(serverFluidToSpritePatternForSlots(Seq::kWine, 12u, FluidMapping::Srv) == 7u &&
              serverFluidToSpritePatternForSlots(18u, 12u, FluidMapping::Srv) == 0u,
          "SRV fluid mapping must stay sequential 0..12, >=13 -> 0");

  std::cout << "[PASS] 12-pattern Canary/Crystal fluid slot mapping (P0-07)\n";
}

void testPodiumDirectionDefaults() {
  using Rendering::PodiumRenderer;

  Domain::RenderParityFlags canary_flags{};
  canary_flags.default_podium_direction = 2u; // South

  Domain::RenderParityFlags tfs_flags{};
  tfs_flags.default_podium_direction = 0u; // North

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

  std::cout << "[PASS] PodiumRenderer direction defaults\n";
}

void testResolvedTileHooksDatOnly() {
  Domain::ItemType plain_wall{};
  plain_wall.server_id = 1050u;
  plain_wall.client_id = 1050u;

  Domain::ItemType wall_with_dat_east{};
  wall_with_dat_east.server_id = 1051u;
  wall_with_dat_east.client_id = 1051u;
  wall_with_dat_east.flags = Domain::ItemFlag::HookEast;

  Domain::ItemType wall_with_dat_south{};
  wall_with_dat_south.server_id = 1052u;
  wall_with_dat_south.client_id = 1052u;
  wall_with_dat_south.flags = Domain::ItemFlag::HookSouth;

  // Plain wall without DAT hook flags must leave both hooks false
  Rendering::ResolvedTileHooks hooks;
  hooks.accumulate(&plain_wall);
  require(!hooks.hook_south && !hooks.hook_east,
          "Plain wall without DAT hook flags must not set hooks");

  // Explicit DAT HookEast applies directly
  hooks.accumulate(&wall_with_dat_east);
  require(!hooks.hook_south && hooks.hook_east,
          "Explicit DAT HookEast must set hook_east");

  // Explicit DAT HookSouth accumulates alongside HookEast and wins in PatternCalculator
  hooks.accumulate(&wall_with_dat_south);
  require(hooks.hook_south && hooks.hook_east,
          "Explicit DAT HookSouth must set hook_south");

  Domain::ItemType hangable{};
  hangable.flags = Domain::ItemFlag::IsHangable;
  hangable.pattern_x = 3;
  Domain::MapPatternContext pctx{};
  require(Domain::calculateMapPattern(hangable, pctx).x == 0u,
          "Hangable without DAT hooks must select unhooked pattern 0");
  pctx.hook_east = true;
  require(Domain::calculateMapPattern(hangable, pctx).x == 2u,
          "Hangable with DAT HookEast must select pattern 2");
  pctx.hook_south = true;
  require(Domain::calculateMapPattern(hangable, pctx).x == 1u,
          "Hangable with both DAT HookSouth and HookEast must prefer South (pattern 1)");

  std::cout << "[PASS] ResolvedTileHooks explicit DAT HookSouth/HookEast only\n";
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

  // 3. P1-03 (order 1 before order 2, standard FIFO) + P0-15 + P1-28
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
            "P1-03: order 1 (201) must precede order 2 (301, 302) in standard FIFO order");
    require(com.empty(),
            "P0-15 & P1-28: deprecated and zero-client-id items must be skipped in preview");
  }

  std::cout << "[PASS] IngamePreviewTileStack 10-thing cap, Canary reservation, FIFO & filters\n";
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

  require(Rendering::TilePartCollector::isBlockingMultiTileCommon(&mixed, dims),
          "P2-02: TilePartCollector must scan all non-zero sprite_ids for >32px dimensions");

  Domain::ItemType small_only = mixed;
  small_only.sprite_ids = {1u, 3u};
  require(!Rendering::TilePartCollector::isBlockingMultiTileCommon(&small_only, dims),
          "32x32-only item must not classify as blocking multi-tile common");

  std::cout << "[PASS] Mixed-size sprite_ids occlusion scan (P2-02)\n";
}

void testVisualElevationAndVisualHooks() {
  // P1-11: DAT visual elevation (elevation=8, !HasElevation) shifts preview stack elevation;
  // OTB HasElevation with 0px elevation produces 0 visual shift.
  Domain::ItemType ground_t{};
  ground_t.server_id = 100; ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground; ground_t.sprite_ids = {1};

  Domain::ItemType datElev{};
  datElev.server_id = 700; datElev.client_id = 700;
  datElev.elevation = 8u; datElev.sprite_ids = {2};
  datElev.flags = Domain::ItemFlag::AlwaysOnBottom; // !hasElevation()
  datElev.always_on_top_order = 1;
  require(!datElev.hasElevation() && datElev.elevationPixels() == 8u,
          "P1-11: DAT visual elevation must return elevationPixels()==8 without HasElevation");

  Domain::ItemType zeroPxElev{};
  zeroPxElev.server_id = 701; zeroPxElev.client_id = 701;
  zeroPxElev.elevation = 0u; zeroPxElev.sprite_ids = {3};
  zeroPxElev.flags = Domain::ItemFlag::AlwaysOnBottom | Domain::ItemFlag::HasElevation;
  zeroPxElev.always_on_top_order = 1;
  require(zeroPxElev.hasElevation() && zeroPxElev.elevationPixels() == 0u,
          "P1-11: HasElevation with 0px elevation must yield elevationPixels()==0");

  auto always_flat = [](const Domain::ItemType *) { return true; };
  auto never_multi = [](const Domain::ItemType *) { return false; };
  Domain::RenderParityFlags tfs{};
  {
    Domain::Tile t({10, 10, 7});
    t.emplaceGround(100, &ground_t);
    auto it = std::make_unique<Domain::Item>(700);
    it->setType(&datElev);
    t.addItemDirect(std::move(it));
    std::vector<Rendering::ItemRenderer::RenderItem> bot, com, top;
    const auto out = Rendering::collectPreviewTileStack(
        t, nullptr, nullptr, tfs, false, false, always_flat, never_multi, bot, com, top);
    require(out.elevation == 8.0f,
            "P1-11: collectPreviewTileStack must accumulate elevationPixels()=8 without HasElevation");
  }
  {
    Domain::Tile t({11, 10, 7});
    t.emplaceGround(100, &ground_t);
    auto it = std::make_unique<Domain::Item>(701);
    it->setType(&zeroPxElev);
    t.addItemDirect(std::move(it));
    std::vector<Rendering::ItemRenderer::RenderItem> bot, com, top;
    const auto out = Rendering::collectPreviewTileStack(
        t, nullptr, nullptr, tfs, false, false, always_flat, never_multi, bot, com, top);
    require(out.elevation == 0.0f,
            "P1-11: collectPreviewTileStack must yield 0 elevation when elevationPixels()==0");
  }

  // P2-02: ResolvedTileHooks & PreviewMultiCellLayout use visualHookSouth/East (DAT)
  // even when gameplay HookSouth/HookEast flags are absent (TFS OTB+DAT).
  Domain::ItemType datHookWall{};
  datHookWall.server_id = 710;
  datHookWall.client_id = 710;
  datHookWall.flags = Domain::ItemFlag::HasDatHooks |
                      Domain::ItemFlag::DatHookSouth |
                      Domain::ItemFlag::DatHookEast; // gameplay HookSouth/East remain false

  Domain::Tile hookTile({10, 10, 7});
  auto wallItem = std::make_unique<Domain::Item>(710);
  wallItem->setType(&datHookWall);
  hookTile.addItemDirect(std::move(wallItem));
  Rendering::ResolvedTileHooks resolvedHooks;
  for (const auto &it : hookTile.getItems()) {
    resolvedHooks.accumulate(it->getType());
  }
  require(resolvedHooks.hook_south && resolvedHooks.hook_east,
          "P2-02: ResolvedTileHooks must respect DAT visualHookSouth/East");

  Domain::ItemType hangable{};
  hangable.server_id = 711;
  hangable.client_id = 711;
  hangable.flags = Domain::ItemFlag::IsHangable |
                   Domain::ItemFlag::HasDatHooks |
                   Domain::ItemFlag::DatHookSouth;
  hangable.pattern_x = 3;
  Services::Preview::PreviewItemData prevData{};
  prevData.itemId = 711;
  const auto layout = Presentation::resolvePreviewItemPatternLayout(
      prevData, hangable, {10, 10, 7}, nullptr, nullptr, nullptr,
      Presentation::PreviewItemPatternOptions{.replaceMapHooks = true});
  require(layout.patternOffset == 1u,
          "P2-02: PreviewMultiCellLayout must select South hook pattern (1) from visualHookSouth()");

  std::cout << "[PASS] Visual elevationPixels() and visualHook* parity (P1-11, P2-02)\n";
}

} // namespace

TME_TEST_MAIN(VisualParityTests) {
  try {
    testCanary12PatternFluidSlots();
    testPodiumDirectionDefaults();
    testResolvedTileHooksDatOnly();
    testIngamePreviewStackCapAndQuirks();
    testMixedSizeSpriteOcclusionScan();
    testVisualElevationAndVisualHooks();
    std::cout << "ALL VisualParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "VisualParityTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
