#pragma once

#include "Domain/PatternCalculator.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/TechnicalItemRegistry.h"
#include <algorithm>
#include <cmath>
#include <toml++/toml.hpp>
#include <utility>

namespace CreatureSpawnFlagTestParts {

void testSpawnTintNpcRadiusAndAllFlags(
    const MapEditor::Domain::ItemType *groundType) {
  using namespace MapEditor;

  // S5: SpawnTintPass uses max(radius, npc_radius) for bounds and creature count
  {
    Domain::ChunkedMap map;
    const Domain::Position center{16, 16, 7};
    auto *centerTile = map.getOrCreateTile(center);
    centerTile->setSpawn(std::make_unique<Domain::Spawn>(
        center, 2, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 6));
    map.getOrCreateTile({18, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
    map.getOrCreateTile({22, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Guide", 60, 2, true));
    map.getOrCreateTile({24, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Outside", 60, 2, true));

    Rendering::OverlayCollector collector;
    Services::ViewSettings view;
    view.show_spawns = true;
    std::vector<Domain::Chunk *> chunkBuf;

    // Viewport around center
    Rendering::SpawnTintPass::collectVisibleSpawns(
        map, 7, Rendering::VisibleBounds{15, 15, 17, 17}, collector, view, chunkBuf);
    bool foundCenter = false;
    for (const auto &entry : collector.spawn_radii) {
      if (entry.center_x == center.x && entry.center_y == center.y) {
        require(entry.radius == 6 && entry.creature_count == 2,
                "S5: SpawnTintPass must use max(radius, npc_radius)==6 and count dist-6 NPC");
        foundCenter = true;
      }
    }
    require(foundCenter, "S5: SpawnTintPass did not collect shared spawn");

    // Off-viewport center whose npc_radius (6) reaches visible x=22
    collector.clear();
    Rendering::SpawnTintPass::collectVisibleSpawns(
        map, 7, Rendering::VisibleBounds{21, 15, 25, 17}, collector, view, chunkBuf);
    bool foundOffVp = false;
    for (const auto &entry : collector.spawn_radii) {
      if (entry.center_x == center.x && entry.center_y == center.y) {
        require(entry.radius == 6 && entry.creature_count == 2,
                "S5: off-viewport SpawnTintPass radius/count mismatch for npc_radius > radius");
        foundOffVp = true;
      }
    }
    require(foundOffVp, "S5: off-viewport spawn with npc_radius=6 was missed");
  }

  // F2 + All 4 playable FlagBrushes (PZ, NoPvP, NoLogout, PvPZone)
  {
    Domain::ChunkedMap map;
    Domain::History::HistoryManager history;
    Brushes::BrushRegistry registry;
    Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);

    struct FlagCase {
      Domain::TileFlag flag;
      Brushes::FlagBrush *(Brushes::BrushController::*getter)();
      const char *name;
    };
    const FlagCase cases[] = {
        {Domain::TileFlag::ProtectionZone,
         &Brushes::BrushController::getPZBrush, "PZ"},
        {Domain::TileFlag::NoPvp,
         &Brushes::BrushController::getNoPvpBrush, "NoPvP"},
        {Domain::TileFlag::NoLogout,
         &Brushes::BrushController::getNoLogoutBrush, "NoLogout"},
        {Domain::TileFlag::PvpZone,
         &Brushes::BrushController::getPvpZoneBrush, "PvPZone"},
    };

    for (int i = 0; i < 4; ++i) {
      const auto &fc = cases[i];
      const Domain::Position voidPos{30 + i * 2, 10, 7};
      const Domain::Position gndPos{31 + i * 2, 10, 7};
      putGround(map, gndPos, groundType);

      auto *brush = (controller.*fc.getter)();
      ::TestHarness::setTestBrush(controller, brush);
      require(!brush->canDraw(map, voidPos), "FlagBrush allowed void tile");
      require(brush->canDraw(map, gndPos), "FlagBrush rejected ground tile");

      Brushes::DrawContext ctx;
      ctx.ownerBrushId = registry.getBrushId(brush);
      auto *tile = map.getTile(gndPos);
      const uint32_t revBeforeDraw = map.getRevision();
      brush->draw(map, tile, ctx);
      require(tile->hasFlag(fc.flag) && map.getRevision() != revBeforeDraw,
              "FlagBrush::draw failed to set flag or mark map changed");

      // F2: no-op draw with same flag & ownerBrushId must NOT bump modified state
      const uint32_t revAfterDraw = map.getRevision();
      brush->draw(map, tile, ctx);
      require(map.getRevision() == revAfterDraw,
              "F2: FlagBrush::draw no-op mutated map modified state");

      // Undraw removes flag and marks changed
      const uint32_t revBeforeUndraw = map.getRevision();
      brush->undraw(map, tile);
      require(!tile->hasFlag(fc.flag) && map.getRevision() != revBeforeUndraw,
              "FlagBrush::undraw failed to remove flag or mark changed");

      // F2: no-op undraw on unflagged tile must NOT bump modified state
      const uint32_t revAfterUndraw = map.getRevision();
      brush->undraw(map, tile);
      require(map.getRevision() == revAfterUndraw,
              "F2: FlagBrush::undraw no-op mutated map modified state");
    }
  }

  // OTBM round-trip for all 4 playable flags + Refresh
  {
    Domain::ItemDefinitionStore store;
    store.setItems({*groundType});

    Domain::ChunkedMap map;
    map.createNew(64, 64, 1098, static_cast<uint32_t>(IO::OtbmVersion::V3), 3, 57);
    const std::pair<Domain::Position, Domain::TileFlag> flagTiles[] = {
        {{10, 10, 7}, Domain::TileFlag::ProtectionZone},
        {{11, 10, 7}, Domain::TileFlag::NoPvp},
        {{12, 10, 7}, Domain::TileFlag::NoLogout},
        {{13, 10, 7}, Domain::TileFlag::PvpZone},
        {{14, 10, 7}, Domain::TileFlag::Refresh},
        {{15, 10, 7},
         Domain::TileFlag::ProtectionZone | Domain::TileFlag::NoLogout |
             Domain::TileFlag::Refresh},
    };
    for (const auto &[pos, flag] : flagTiles) {
      putGround(map, pos, groundType);
      map.getTile(pos)->setFlags(flag);
    }

    const auto otbmPath =
        std::filesystem::temp_directory_path() / "tme_csf_flags_roundtrip.otbm";
    const auto wRes =
        IO::OtbmWriter::write(otbmPath, map, IO::OtbmVersion::V3, &store);
    require(wRes.success, "Flag OTBM write failed");
    const auto rRes = IO::OtbmReader::read(otbmPath, &store);
    std::error_code ec;
    std::filesystem::remove(otbmPath, ec);
    require(rRes.success && rRes.map != nullptr, "Flag OTBM read failed");
    for (const auto &[pos, expectedFlag] : flagTiles) {
      const auto *rt = rRes.map->getTile(pos);
      require(rt && rt->getFlags() == expectedFlag,
              "Flag OTBM round-trip lost or altered TileFlag bits");
    }
  }
}

void testFlagBrushClustersAndCleanup(
    const MapEditor::Domain::ItemType *groundType) {
  using namespace MapEditor;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Brushes::BrushRegistry registry;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);

  const Domain::Position voidPos{10, 10, 7};
  const Domain::Position groundPos{11, 10, 7};
  putGround(map, groundPos, groundType);

  ::TestHarness::setTestBrush(controller, controller.getPZBrush());
  require(!controller.getPZBrush()->canDraw(map, voidPos),
          "FlagBrush allowed void tile");
  require(controller.getPZBrush()->canDraw(map, groundPos),
          "FlagBrush rejected ground tile");
  require(!controller.applyBrush(voidPos), "FlagBrush applied on void tile");
  require(controller.applyBrush(groundPos), "FlagBrush failed on ground tile");
  require(map.getTile(groundPos)->hasFlag(Domain::TileFlag::ProtectionZone),
          "PZ flag missing");

  // undraw works even without ground
  auto *voidTile = map.getOrCreateTile(voidPos);
  voidTile->addFlag(Domain::TileFlag::ProtectionZone);
  controller.getPZBrush()->undraw(map, voidTile);
  require(!voidTile->hasFlag(Domain::TileFlag::ProtectionZone),
          "FlagBrush::undraw required ground");

  // cleanInvalidZones clears BOTH opaque data and flags on groundless tiles only
  auto opaqueState = std::make_unique<Domain::InvalidZoneState>();
  opaqueState->unknownMapFlags = 0x100u;
  opaqueState->opaqueAttributes.push_back({0x7Fu, {1, 2, 3}});
  map.getTile(groundPos)->setOpaqueData(std::move(opaqueState));
  voidTile->addFlag(Domain::TileFlag::NoLogout);
  voidTile->addFlag(Domain::TileFlag::PvpZone);
  const auto cleanRes = Services::MapCleanupService::cleanInvalidZones(map);
  require(cleanRes.items_removed == 3,
          "cleanInvalidZones removed unexpected count");
  require(!map.getTile(groundPos)->hasOpaqueData() &&
              !voidTile->hasFlag(Domain::TileFlag::NoLogout) &&
              map.getTile(groundPos)->hasFlag(Domain::TileFlag::ProtectionZone),
          "cleanInvalidZones did not clear opaque data / preserve ground flags");

  // ClientDataService::addMissingCreatureType creates non-colliding placeholder
  Services::ClientDataService missingCd;
  auto *phMon = missingCd.addMissingCreatureType("UnknownFoo", false);
  auto *phNpc = missingCd.addMissingCreatureType("UnknownFoo", true);
  require(phMon && phNpc && phMon != phNpc &&
              missingCd.getCreatureType("UnknownFoo", false) == phMon &&
              missingCd.getCreatureType("UnknownFoo", true) == phNpc,
          "addMissingCreatureType failed or collided between monster and NPC");

  // TileFlagClusters PoI + overlapping flag collision offsets
  Services::Zones::TileFlagClusters finder;
  std::vector<Services::Zones::VisibleFlagTile> vis;
  const uint8_t bothMask =
      Services::Zones::kFlagMaskPz | Services::Zones::kFlagMaskNoPvp;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      vis.push_back({x, y, bothMask});
    }
  }
  const auto &badges = finder.findClusters(7, {0, 0, 4, 4}, vis);
  require(badges.size() == 2, "expected 2 overlapping flag cluster badges");
  require(badges[0].offset_y != badges[1].offset_y ||
              badges[0].offset_x != badges[1].offset_x,
          "overlapping flag cluster badges were not separated");
}

void testHouseExitParity(const MapEditor::Domain::ItemType *groundType,
                         const MapEditor::Domain::ItemType *blockingType) {
  using namespace MapEditor;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Brushes::BrushRegistry registry;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);

  map.addHouse(std::make_unique<Domain::House>(1));
  map.addHouse(std::make_unique<Domain::House>(2));

  const Domain::Position exitPos{50, 50, 7};
  const Domain::Position movedPos{51, 50, 7};
  const Domain::Position blockPos{52, 50, 7};
  const Domain::Position houseTilePos{53, 50, 7};
  putGround(map, exitPos, groundType);
  putGround(map, movedPos, groundType);
  putGround(map, blockPos, groundType);
  auto wallItem = std::make_unique<Domain::Item>(blockingType->server_id);
  wallItem->setType(blockingType);
  map.getTile(blockPos)->addItem(std::move(wallItem));
  putGround(map, houseTilePos, groundType);
  map.getTile(houseTilePos)->setHouseId(1);

  controller.getHouseExitBrush()->setHouseId(0);
  require(controller.getHouseExitBrush()->diagnoseDraw(map, exitPos) ==
              Brushes::HouseExitRejectReason::NoHouseSelected,
          "diagnoseDraw missed NoHouseSelected");
  controller.getHouseExitBrush()->setHouseId(1);
  require(controller.getHouseExitBrush()->diagnoseDraw(map, {99, 99, 7}) ==
              Brushes::HouseExitRejectReason::NoGround,
          "diagnoseDraw missed NoGround");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, houseTilePos) ==
              Brushes::HouseExitRejectReason::InsideHouse,
          "diagnoseDraw missed InsideHouse");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, blockPos) ==
              Brushes::HouseExitRejectReason::BlockingTile,
          "diagnoseDraw missed BlockingTile");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, exitPos) ==
              Brushes::HouseExitRejectReason::None,
          "diagnoseDraw rejected valid exit tile");

  // ZoneBrushPreviewProvider marks invalid tiles for HouseExitBrush
  Services::Preview::BrushPreviewFactory previewFactory;
  auto exitPreview = previewFactory.createProvider(
      controller.getHouseExitBrush(), nullptr, &map, &registry, nullptr);
  require(exitPreview != nullptr, "HouseExitBrush preview missing");
  exitPreview->updateCursorPosition(blockPos);
  exitPreview->prepare();
  require(!exitPreview->getTiles().empty() &&
              exitPreview->getTiles()[0].is_invalid,
          "HouseExitBrush preview did not mark blocking tile invalid");
  exitPreview->updateCursorPosition(exitPos);
  exitPreview->prepare();
  require(!exitPreview->getTiles().empty() &&
              !exitPreview->getTiles()[0].is_invalid,
          "HouseExitBrush preview falsely marked valid tile invalid");

  ::TestHarness::setTestBrush(controller, controller.getHouseExitBrush());
  require(!controller.getHouseExitBrush()->canDraw(map, blockPos),
          "HouseExitBrush allowed blocking tile");
  require(controller.applyBrush(exitPos), "House 1 exit paint failed");

  controller.getHouseExitBrush()->setHouseId(2);
  require(controller.applyBrush(exitPos), "House 2 shared exit paint failed");
  require(map.getTile(exitPos)->getHouseExitIds().size() == 2,
          "Shared exit tile lost first house ID");

  // Move house 1 exit -> house 2 stays on exitPos
  controller.getHouseExitBrush()->setHouseId(1);
  require(controller.applyBrush(movedPos), "House 1 move exit failed");
  require(map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(exitPos)->hasHouseExit(1) &&
              map.getTile(exitPos)->getHouseExitBrushId() !=
                  Brushes::InvalidBrushId,
          "Moving House 1 exit corrupted House 2 exit state");

  // Undo restores House 1 exit back to shared exitPos
  history.undo(&map, nullptr);
  require(map.getTile(exitPos)->hasHouseExit(1) &&
              map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(movedPos)->hasHouseExit(1),
          "Undo did not restore multi-house exit IDs");

  // Removing House 2 clears only House 2; House 1 remains
  controller.getHouseExitBrush()->setHouseId(2);
  require(controller.eraseBrush(exitPos), "House 2 exit undraw failed");
  require(map.getTile(exitPos)->hasHouseExit(1) &&
              !map.getTile(exitPos)->hasHouseExit(2),
          "Erasing House 2 exit wiped House 1 exit");

  // Smart-pick on house tile without exit must NOT return a house exit
  require(!controller
               .resolveBrushFromTile(*map.getTile(houseTilePos),
                                     Brushes::BrushPickMode::HouseExit)
               .has_value(),
          "HouseExit smart-pick falsely matched plain house tile");

  // Non-draggable stroke guard: dragging HouseExitBrush only paints first tile
  controller.getHouseExitBrush()->setHouseId(2);
  controller.beginStroke(0, false);
  controller.continueStroke(exitPos);
  controller.continueStroke(movedPos);
  controller.endStroke();
  require(map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(movedPos)->hasHouseExit(2),
          "Non-draggable HouseExitBrush painted second tile during drag");
}

void testCreaturePreviewParityAndOcclusion(
    const MapEditor::Domain::ItemType *groundType) {
  using namespace MapEditor;

  // 1) Multi-tile / multi-layer lookItem layout, sparse (0,0)==0, repeated
  //    single-sprite, and edge-snapped fractional zoom seam continuity.
  {
    struct FakeTex {
      uint32_t sid = 0;
      int w = 32;
      int h = 32;
    };
    struct EmittedCell {
      uint32_t sid = 0;
      float seX = 0.0f;
      float seY = 0.0f;
    };

    // 2x2 x 2-layer lookItem (Shredderthrower-style pillar)
    Domain::ItemDefinition pillar{};
    pillar.server_id = 1551;
    pillar.client_id = 1551;
    pillar.width = 2;
    pillar.height = 2;
    pillar.layers = 2;
    pillar.draw_offset_x = 8;
    pillar.draw_offset_y = 8;
    pillar.sprite_ids = {100, 101, 102, 103, 200, 201, 202, 203};

    std::vector<FakeTex> pool;
    pool.reserve(16);
    Presentation::PreviewMultiCellScratch<const FakeTex *> scratch;
    Presentation::PreviewItemPatternLayout layout{2, 2, 2, 0};
    std::vector<EmittedCell> emitted;
    constexpr float kSeX = 124.0f; // screen(100) + 32 - offset(8)
    constexpr float kSeY = 124.0f;
    Presentation::layoutPreviewMultiCellItem(
        pillar, layout, kSeX, kSeY, 1.0f, scratch,
        [&](uint32_t sid, int &outW, int &outH) -> const FakeTex * {
          pool.push_back(FakeTex{sid, 32, 32});
          outW = 32;
          outH = 32;
          return &pool.back();
        },
        [&](const FakeTex *tex, float cellSeX, float cellSeY) {
          emitted.push_back({tex->sid, cellSeX, cellSeY});
        });
    require(emitted.size() == 8u,
            "2x2x2 lookItem must emit all 8 sub-tile layer cells");
    // Emission order: cy=0..1, cx=0..1, layer=0..1.
    require(emitted[0].sid == 100 && emitted[0].seX == 124.0f &&
                emitted[0].seY == 124.0f,
            "Cell (0,0,layer0) SE anchor mismatch");
    require(emitted[1].sid == 200 && emitted[1].seX == 124.0f &&
                emitted[1].seY == 124.0f,
            "Cell (0,0,layer1) SE anchor mismatch");
    require(emitted[2].sid == 101 && emitted[2].seX == 92.0f &&
                emitted[2].seY == 124.0f,
            "Cell (1,0,layer0) SE anchor mismatch");
    require(emitted[4].sid == 102 && emitted[4].seX == 124.0f &&
                emitted[4].seY == 92.0f,
            "Cell (0,1,layer0) SE anchor mismatch");
    require(emitted[6].sid == 103 && emitted[6].seX == 92.0f &&
                emitted[6].seY == 92.0f && emitted[7].sid == 203,
            "Cell (1,1) SE anchor or layer1 mismatch");

    // Sparse (0,0) == 0 must skip empty SE cell while preserving 32px stride.
    Domain::ItemDefinition sparse{};
    sparse.server_id = 1552;
    sparse.client_id = 1552;
    sparse.width = 2;
    sparse.height = 2;
    sparse.layers = 1;
    sparse.sprite_ids = {0, 301, 302, 303};
    pool.clear();
    emitted.clear();
    Presentation::PreviewItemPatternLayout sparseLayout{2, 2, 1, 0};
    Presentation::layoutPreviewMultiCellItem(
        sparse, sparseLayout, 100.0f, 100.0f, 1.0f, scratch,
        [&](uint32_t sid, int &outW, int &outH) -> const FakeTex * {
          pool.push_back(FakeTex{sid, 32, 32});
          outW = 32;
          outH = 32;
          return &pool.back();
        },
        [&](const FakeTex *tex, float cellSeX, float cellSeY) {
          emitted.push_back({tex->sid, cellSeX, cellSeY});
        });
    require(emitted.size() == 3u && emitted[0].sid == 301 &&
                emitted[0].seX == 68.0f && emitted[0].seY == 100.0f &&
                emitted[1].sid == 302 && emitted[1].seX == 100.0f &&
                emitted[1].seY == 68.0f && emitted[2].sid == 303 &&
                emitted[2].seX == 68.0f && emitted[2].seY == 68.0f,
            "Sparse (0,0)==0 lookItem must emit remaining 3 cells with 32px stride");

    // Repeated single-sprite 2x2 item must fill all 4 sub-tiles.
    Domain::ItemDefinition repeated{};
    repeated.server_id = 1553;
    repeated.client_id = 1553;
    repeated.width = 2;
    repeated.height = 2;
    repeated.layers = 1;
    repeated.sprite_ids = {555};
    pool.clear();
    emitted.clear();
    Presentation::layoutPreviewMultiCellItem(
        repeated, sparseLayout, 100.0f, 100.0f, 1.0f, scratch,
        [&](uint32_t sid, int &outW, int &outH) -> const FakeTex * {
          pool.push_back(FakeTex{sid, 32, 32});
          outW = 32;
          outH = 32;
          return &pool.back();
        },
        [&](const FakeTex *tex, float cellSeX, float cellSeY) {
          emitted.push_back({tex->sid, cellSeX, cellSeY});
        });
    require(emitted.size() == 4u && emitted[0].sid == 555 &&
                emitted[3].sid == 555 && emitted[3].seX == 68.0f &&
                emitted[3].seY == 68.0f,
            "Repeated single-sprite 2x2 lookItem must emit all 4 cells");

    // Edge-snapped fractional zoom: verify adjacent cells from production
    // layoutPreviewMultiCellItem + computeEdgeSnappedCellRect share exact
    // integer boundaries with zero gap.
    for (const float fracZoom : {1.3333f, 0.75f}) {
      std::vector<Rendering::SnappedScreenRect> snapped;
      pool.clear();
      Presentation::layoutPreviewMultiCellItem(
          repeated, sparseLayout, 100.0f, 100.0f, fracZoom, scratch,
          [&](uint32_t sid, int &outW, int &outH) -> const FakeTex * {
            pool.push_back(FakeTex{sid, 32, 32});
            outW = 32;
            outH = 32;
            return &pool.back();
          },
          [&](const FakeTex *tex, float cellSeX, float cellSeY) {
            snapped.push_back(Rendering::computeEdgeSnappedCellRect(
                cellSeX, cellSeY, static_cast<float>(tex->w),
                static_cast<float>(tex->h), fracZoom));
          });
      require(snapped.size() == 4u && snapped[0].x1 > snapped[0].x0 &&
                  snapped[0].y1 > snapped[0].y0 &&
                  snapped[1].x1 == snapped[0].x0 &&
                  snapped[2].y1 == snapped[0].y0 &&
                  snapped[3].x1 == snapped[2].x0 &&
                  snapped[3].y1 == snapped[1].y0,
              "Edge-snapped fractional zoom cells must share exact integer edges");
    }

    // Positional lookItem map pattern parity (has_subtype = false).
    Domain::ItemDefinition patItem{};
    patItem.pattern_x = 2;
    patItem.pattern_y = 2;
    Domain::MapPatternContext pctx{};
    pctx.tile_x = 5;
    pctx.tile_y = 4;
    pctx.tile_z = 7;
    pctx.has_subtype = false;
    const auto mapPat = Domain::calculateMapPattern(patItem, pctx);
    require(mapPat.x == 1u && mapPat.y == 0u && mapPat.z == 0u,
            "lookItem map pattern must use world (x%px, y%py, z%pz)");
  }

  // 2) Mounted outfit draw origin parity: mount at -2*mount_offset, rider at -mount_offset.
  {
    const glm::vec2 screenPos(200.0f, 160.0f);
    const glm::vec2 mountOffset(8.0f, 8.0f);
    const glm::vec2 outfitOffset(12.0f, 6.0f);
    const auto origins = Rendering::computeMountedDrawOrigins(
        screenPos, mountOffset, outfitOffset);
    const glm::vec2 effectiveMountPos = origins.mount_origin - mountOffset;
    const glm::vec2 effectiveRiderPos = origins.rider_origin - outfitOffset;
    require(effectiveMountPos.x == 184.0f && effectiveMountPos.y == 144.0f,
            "Mounted mount effective draw origin must equal screen_pos - 2*mount_offset");
    require(effectiveRiderPos.x == 192.0f && effectiveRiderPos.y == 152.0f,
            "Mounted rider effective draw origin must equal screen_pos - mount_offset");
  }

  // 3) Underlying map tile elevation & multi-tile creature occlusion reach.
  {
    Services::ClientDataService cd;
    Domain::ItemDefinition gDef = *groundType;
    gDef.client_id = 100;
    gDef.sprite_ids = {1};

    Domain::ItemDefinition parcel{};
    parcel.server_id = 300;
    parcel.client_id = 300;
    parcel.flags = Domain::ItemFlag::HasElevation;
    parcel.elevation = 8;
    parcel.sprite_ids = {2};

    Domain::ItemDefinition onTopElev{};
    onTopElev.server_id = 301;
    onTopElev.client_id = 301;
    onTopElev.flags = Domain::ItemFlag::HasElevation | Domain::ItemFlag::OnTop;
    onTopElev.elevation = 10;
    onTopElev.sprite_ids = {3};

    Domain::ItemDefinition techElev{};
    techElev.server_id = 302;
    techElev.client_id = 302;
    techElev.flags = Domain::ItemFlag::HasElevation;
    techElev.elevation = 10;
    techElev.sprite_ids = {4};

    Domain::ItemDefinition pillarLookItem{};
    pillarLookItem.server_id = 1551;
    pillarLookItem.client_id = 2551;
    pillarLookItem.width = 2;
    pillarLookItem.height = 2;
    pillarLookItem.draw_offset_x = 8;
    pillarLookItem.draw_offset_y = 8;
    pillarLookItem.sprite_ids = {10, 11, 12, 13};

    Domain::ItemDefinition zeroOffset2x2{};
    zeroOffset2x2.server_id = 1552;
    zeroOffset2x2.client_id = 2552;
    zeroOffset2x2.width = 2;
    zeroOffset2x2.height = 2;
    zeroOffset2x2.sprite_ids = {14, 15, 16, 17};

    Domain::ItemDefinition occ3x1{};
    occ3x1.server_id = 900;
    occ3x1.client_id = 900;
    occ3x1.width = 3;
    occ3x1.height = 1;
    occ3x1.sprite_ids = {20, 21, 22};

    cd.getMutableItemDefinitionStore().setItems(
        {gDef, parcel, onTopElev, techElev, pillarLookItem, zeroOffset2x2,
         occ3x1});

    IO::ClientItem demonOutcast{};
    demonOutcast.id = 590;
    demonOutcast.width = 2;
    demonOutcast.height = 2;
    demonOutcast.has_offset = true;
    demonOutcast.offset_x = 8;
    demonOutcast.offset_y = 8;
    demonOutcast.sprite_ids = {30, 31, 32, 33};
    cd.registerOutfitData(demonOutcast);

    IO::ClientItem rider{};
    rider.id = 128;
    rider.width = 1;
    rider.height = 1;
    rider.pattern_z = 2;
    rider.sprite_ids = {40, 41};
    cd.registerOutfitData(rider);

    IO::ClientItem bigMount{};
    bigMount.id = 368;
    bigMount.width = 2;
    bigMount.height = 2;
    bigMount.has_offset = true;
    bigMount.offset_x = 8;
    bigMount.offset_y = 8;
    bigMount.sprite_ids = {50, 51, 52, 53};
    cd.registerOutfitData(bigMount);

    Domain::ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Domain::Position pos{5, 5, 7};
    auto *tile = map.getOrCreateTile(pos);
    tile->emplaceGround(100, cd.getItemTypeByServerId(100));
    auto addMapItem = [&](uint32_t sid) {
      auto it = std::make_unique<Domain::Item>(sid);
      it->setType(cd.getItemTypeByServerId(sid));
      tile->addItemDirect(std::move(it));
    };
    addMapItem(300); // +8
    addMapItem(301); // OnTop -> ignored
    addMapItem(302); // Technical -> ignored when techReg supplied

    Services::ConfigService techCfg;
    setConfigArray(techCfg, "technical_items.invisible_walls.server_ids", toml::array{302});
    setConfigArray(techCfg, "technical_items.invisible_walls.client_ids", toml::array{});
    Services::TechnicalItemRegistry techReg;
    techReg.loadFromConfig(techCfg);
    require(Services::Preview::computeMapTileElevationPx(&map, pos, &cd,
                                                         &techReg) == 8.0f,
            "computeMapTileElevationPx must ignore OnTop and technical items");
    addMapItem(300); // +8 -> 16
    addMapItem(300); // +8 -> 24
    addMapItem(300); // +8 -> clamped to 24
    require(Services::Preview::computeMapTileElevationPx(&map, pos, &cd,
                                                         &techReg) ==
                Config::Rendering::MAX_TILE_ELEVATION,
            "computeMapTileElevationPx must clamp stacked elevation to 24px");

    // Multi-tile lookItem creature reach (server ID & client ID fallback)
    Services::Preview::PreviewTileData lookTile(0, 0, 0);
    lookTile.creature_name = "Shredderthrower";
    lookTile.creature_outfit = Domain::Outfit{.lookItem = 1551};
    const auto rLookServer =
        Services::Preview::computeCreatureTileReach(lookTile, 0, &cd);
    require(rLookServer.reachX == 2 && rLookServer.reachY == 2,
            "2x2 + offset(8,8) lookItem creature must have reach (2,2)");

    // P2-12: Under OTB, lookItem must NOT fall back to ClientID; under Protobuf/DAT it does.
    lookTile.creature_outfit = Domain::Outfit{.lookItem = 2551};
    const auto rLookClientOtb =
        Services::Preview::computeCreatureTileReach(lookTile, 0, &cd);
    require(rLookClientOtb.reachX == 1 && rLookClientOtb.reachY == 1,
            "OTB lookItem must not fall back to ClientID");

    cd.setDataSource(Domain::ItemDataSource::Protobuf);
    const auto rLookClient =
        Services::Preview::computeCreatureTileReach(lookTile, 0, &cd);
    require(rLookClient.reachX == 2 && rLookClient.reachY == 2,
            "Protobuf lookItem client-ID fallback must resolve reach (2,2)");
    cd.setDataSource(Domain::ItemDataSource::OTB);

    // 2x2 lookType (Demon Outcast) & mounted lookType reach
    Services::Preview::PreviewTileData demonTile(0, 0, 0);
    demonTile.creature_name = "Demon Outcast";
    demonTile.creature_outfit = Domain::Outfit{.lookType = 590};
    const auto rDemon =
        Services::Preview::computeCreatureTileReach(demonTile, 0, &cd);
    require(rDemon.reachX == 2 && rDemon.reachY == 2,
            "2x2 + offset(8,8) lookType creature must have reach (2,2)");

    Domain::CreatureType demonCat{};
    demonCat.name = "Demon Outcast";
    demonCat.outfit.lookType = 590;
    cd.upsertCreatureType(demonCat);
    Services::Preview::PreviewTileData staleDemonTile(0, 0, 0);
    staleDemonTile.creature_name = "Demon Outcast";
    staleDemonTile.creature_outfit = Domain::Outfit{.lookType = 9999};
    const auto rStaleDemon =
        Services::Preview::computeCreatureTileReach(staleDemonTile, 0, &cd);
    require(rStaleDemon.reachX == 2 && rStaleDemon.reachY == 2,
            "Out-of-DAT lookType must resolve catalog reach (2,2) via resolveCreatureDisplayOutfitPtr");

    Services::Preview::PreviewTileData mountedTile(0, 0, 0);
    mountedTile.creature_name = "Rider";
    mountedTile.creature_outfit = Domain::Outfit{.lookType = 128, .lookMount = 368};
    const auto rMounted =
        Services::Preview::computeCreatureTileReach(mountedTile, 0, &cd);
    require(rMounted.reachX == 2 && rMounted.reachY == 2,
            "Mounted 2x2 creature must have reach (2,2)");

    // Underlying map tile elevation expands zero-offset 2x2 lookItem to reach 2.
    auto *occTile = map.getOrCreateTile({7, 3, 7});
    auto occItem = std::make_unique<Domain::Item>(900);
    occItem->setType(cd.getItemTypeByServerId(900));
    occTile->addItemDirect(std::move(occItem));

    Services::Preview::PreviewTileData elevLookTile(0, 0, 0);
    elevLookTile.creature_name = "ElevatedPillar";
    elevLookTile.creature_outfit = Domain::Outfit{.lookItem = 1552};
    Services::Preview::PreviewOcclusionScratch scratch;
    std::vector<Services::Preview::PreviewTileData> pTiles{elevLookTile};
    Services::Preview::collectPreviewSeOccluders(pTiles, pos, &map, &cd,
                                                 scratch, &techReg);
    require(scratch.hasCoveredCell(3, 3, 7),
            "Elevated 2x2 lookItem creature preview must cover (px-2, py-2)");
    const bool foundDiagOcc = std::ranges::any_of(
        scratch.occluders, [](const auto &o) {
          return o.worldPos == Domain::Position{7, 3, 7};
        });
    require(foundDiagOcc,
            "SE 3x1 occluder at (7,3,7) must be collected for reach-2 creature");

    // Ctrl-erase on a tile holding a lookItem creature copies its outfit & dir.
    auto shredder =
        std::make_unique<Domain::Creature>("Shredderthrower", 60, 1, false);
    shredder->outfit.lookType = 0;
    shredder->outfit.lookItem = 1551;
    tile->setCreature(std::move(shredder));
    map.markChanged();

    Services::Preview::CreaturePreviewProvider ctrlProv("Rat", nullptr, 2,
                                                        nullptr, &map);
    ctrlProv.updateCursorPosition(pos);
    ctrlProv.updateModifiers(Brushes::Modifiers::Ctrl);
    ctrlProv.prepare();
    const auto &ctrlTiles = ctrlProv.getTiles();
    require(ctrlTiles.size() == 1u && !ctrlTiles[0].is_erase_preview &&
                ctrlTiles[0].is_invalid &&
                ctrlTiles[0].zone_color ==
                    Services::Preview::kCtrlEraseFootprintColor &&
                ctrlTiles[0].creature_name == "Shredderthrower" &&
                ctrlTiles[0].creature_outfit.has_value() &&
                ctrlTiles[0].creature_outfit->lookItem == 1551 &&
                ctrlTiles[0].creature_direction == 1,
            "Ctrl-erase must copy live lookItem creature without opaque mask");
  }
}

} // namespace CreatureSpawnFlagTestParts
