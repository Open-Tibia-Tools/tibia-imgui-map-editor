#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Properties/MapPropertyService.h"
#include "Tests/TestEntry.h"
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemDefinitionStore;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::Position;
using MapEditor::IO::OtbmReader;
using MapEditor::IO::OtbmWriter;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

ItemDefinitionStore makeStore() {
  ItemDefinitionStore store;
  ItemType ground;
  ground.server_id = 100;
  ground.group = MapEditor::Domain::ItemGroup::Ground;
  ground.name = "grass";

  ItemType sign;
  sign.server_id = 200;
  sign.name = "sign";

  ItemType bag;
  bag.server_id = 300;
  bag.name = "bag";

  ItemType gold;
  gold.server_id = 400;
  gold.name = "gold coin";

  ItemType tp;
  tp.server_id = 500;
  tp.name = "magic forcefield";

  store.setItems({ground, sign, bag, gold, tp});
  return store;
}

void testOtbmRoundTrip() {
  const fs::path tempDir = fs::temp_directory_path() / "tme-otbm-roundtrip-test";
  std::error_code ec;
  fs::remove_all(tempDir, ec);
  fs::create_directories(tempDir);
  const fs::path mapPath = tempDir / "roundtrip.otbm";

  const ItemDefinitionStore store = makeStore();

  ChunkedMap original;
  original.createNew(128, 96, 1098);
  original.setDescription("Round-trip test map");
  original.addTown(1, "Alpha", Position{32, 32, 7});
  original.addWaypoint("SpawnPoint", Position{10, 12, 7});

  const Position pSign{10, 12, 7};
  auto *t1 = original.getOrCreateTile(pSign);
  t1->setGround(std::make_unique<Item>(100));
  t1->addFlag(MapEditor::Domain::TileFlag::ProtectionZone);
  auto sign = std::make_unique<Item>(200);
  sign->setActionId(1234);
  sign->setUniqueId(5678);
  sign->setText("Hello OTBM");
  t1->addItem(std::move(sign));

  const Position pBag{11, 12, 7};
  auto *t2 = original.getOrCreateTile(pBag);
  t2->setGround(std::make_unique<Item>(100));
  auto bag = std::make_unique<Item>(300);
  bag->addContainerItem(std::make_unique<Item>(400));
  t2->addItem(std::move(bag));

  const Position pTp{12, 12, 7};
  auto *t3 = original.getOrCreateTile(pTp);
  t3->setGround(std::make_unique<Item>(100));
  auto tp = std::make_unique<Item>(500);
  tp->setTeleportDestination(Position{40, 50, 6});
  t3->addItem(std::move(tp));

  const auto writeRes = OtbmWriter::write(mapPath, original,
                                          MapEditor::IO::OtbmVersion::V3, &store);
  require(writeRes.success, ("OtbmWriter failed: " + writeRes.error).c_str());

  const auto header = OtbmReader::readHeader(mapPath);
  require(header.success, "OtbmReader::readHeader failed");
  require(header.version.width == 128 && header.version.height == 96,
          "header dimensions mismatch");

  const auto readRes = OtbmReader::read(mapPath, &store);
  require(readRes.success && readRes.map != nullptr,
          ("OtbmReader::read failed: " + readRes.error).c_str());

  const ChunkedMap &loaded = *readRes.map;
  require(loaded.getWidth() == 128 && loaded.getHeight() == 96, "loaded size mismatch");
  require(loaded.getTowns().size() == 1 && loaded.getTown(1)->name == "Alpha",
          "town round-trip mismatch");
  require(loaded.getWaypoints().size() == 1 &&
              loaded.getWaypoints()[0].name == "SpawnPoint" &&
              loaded.getWaypoints()[0].position == pSign,
          "waypoint round-trip mismatch");

  const auto *lt1 = loaded.getTile(pSign);
  require(lt1 != nullptr &&
              lt1->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone),
          "tile flags mismatch");
  require(lt1->getGround() != nullptr && lt1->getGround()->getServerId() == 100,
          "ground round-trip mismatch");
  require(lt1->getItemCount() == 1, "sign item missing");
  const auto *lsign = lt1->getItem(0);
  require(lsign->getServerId() == 200 && lsign->getActionId() == 1234 &&
              lsign->getUniqueId() == 5678 && lsign->getText() == "Hello OTBM",
          "sign attributes mismatch");
  require(lsign->getType() != nullptr && lsign->getType()->name == "sign",
          "sign ItemType not resolved");

  const auto *lt2 = loaded.getTile(pBag);
  require(lt2 != nullptr && lt2->getItemCount() == 1, "bag missing");
  const auto *lbag = lt2->getItem(0);
  require(lbag->getContainerItems().size() == 1 &&
              lbag->getContainerItems()[0]->getServerId() == 400,
          "container contents round-trip mismatch");

  const auto *lt3 = loaded.getTile(pTp);
  require(lt3 != nullptr && lt3->getItemCount() == 1, "teleport missing");
  const auto *ltp = lt3->getItem(0);
  require(ltp->getTeleportDestination() != nullptr &&
              *ltp->getTeleportDestination() == Position{40, 50, 6},
          "teleport destination round-trip mismatch");

  fs::remove_all(tempDir, ec);
}

void testParallelOverlappingTileAreaDeterminism() {
  using MapEditor::IO::NodeFileWriteHandle;
  using MapEditor::IO::OtbmAttribute;
  using MapEditor::IO::OtbmNode;
  using MapEditor::IO::OtbmVersion;

  const fs::path tempDir =
      fs::temp_directory_path() / "tme-otbm-parallel-order-test";
  std::error_code ec;
  fs::remove_all(tempDir, ec);
  fs::create_directories(tempDir);
  const fs::path mapPath = tempDir / "overlapping_areas.otbm";

  const ItemDefinitionStore store = makeStore();
  constexpr int kAreas = 40; // >= 16 triggers multi-worker OtbmFastReader

  {
    NodeFileWriteHandle w(mapPath, "OTBM");
    require(w.isOk(), "Failed to open overlap OTBM for write");

    // RootHeader
    w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
    w.writeU32(static_cast<uint32_t>(OtbmVersion::V2));
    w.writeU16(256);
    w.writeU16(256);
    w.writeU32(3);
    w.writeU32(57);

    // MapData
    w.startNode(static_cast<uint8_t>(OtbmNode::MapData));

    auto writeSignTile = [&](uint8_t lx, uint8_t ly, uint16_t aid,
                             const std::string &txt) {
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(lx);
      w.writeU8(ly);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
      w.writeU16(100);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item));
      w.writeU16(200);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId));
      w.writeU16(aid);
      if (!txt.empty()) {
        w.writeU8(static_cast<uint8_t>(OtbmAttribute::Text));
        w.writeString(txt);
      }
      w.endNode(); // Item
      w.endNode(); // Tile
    };

    for (int i = 0; i < kAreas; ++i) {
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(32); // base_x
      w.writeU16(32); // base_y
      w.writeU8(7);   // base_z

      // Skew byte sizes heavily on area 0 to test byte-balanced range split
      if (i == 0) {
        for (int f = 0; f < 400; ++f) {
          w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
          w.writeU8(static_cast<uint8_t>(64 + (f % 32)));
          w.writeU8(static_cast<uint8_t>(64 + (f / 32)));
          w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
          w.writeU16(100);
          w.endNode();
        }
        writeSignTile(21, 18, 777, "FirstOnly"); // (53, 50, 7)
      }

      // Every TileArea overwrites (50, 50, 7) and house tile (52, 50, 7)
      writeSignTile(18, 18, static_cast<uint16_t>(1000 + i),
                    "Area-" + std::to_string(i));

      w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
      w.writeU8(20); // (52, 50, 7)
      w.writeU8(18);
      w.writeU32(static_cast<uint32_t>(100 + i));
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
      w.writeU16(100);
      w.endNode();

      // Shared house_id=500 across all TileAreas to verify deterministic house->tiles order
      w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
      w.writeU8(8); // (40, 32 + i, 7)
      w.writeU8(static_cast<uint8_t>(i));
      w.writeU32(500u);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
      w.writeU16(100);
      w.endNode();

      // Mid-stream cross-worker overwrite at (55, 50, 7)
      if (i == 10)
        writeSignTile(23, 18, 1010, "MidEarly");
      if (i == 20)
        writeSignTile(23, 18, 2020, "MidLate");
      if (i == kAreas - 1)
        writeSignTile(22, 18, 888, "LastOnly"); // (54, 50, 7)

      w.endNode(); // TileArea
    }

    w.endNode(); // MapData
    w.endNode(); // RootHeader
    w.close();
    require(w.isOk(), "Failed to write overlap OTBM");
  }

  for (int run = 0; run < 10; ++run) {
    // Default parity mode (P2-16): LastDuplicateTileWins across TileAreas & parallel workers
    const auto res = OtbmReader::read(mapPath, &store);
    require(res.success && res.map != nullptr,
            ("Parallel overlap read failed: " + res.error).c_str());
    const ChunkedMap &m = *res.map;

    const auto *t_over = m.getTile(Position{50, 50, 7});
    require(t_over && t_over->getItemCount() == 1,
            "Overlapping tile (50,50,7) missing item");
    require(t_over->getItem(0)->getActionId() == static_cast<uint16_t>(1000 + kAreas - 1) &&
                t_over->getItem(0)->getText() == ("Area-" + std::to_string(kAreas - 1)),
            "Last-duplicate-tile-wins mismatch on overlapping tile (50,50,7)");

    const auto *t_house = m.getTile(Position{52, 50, 7});
    require(t_house && t_house->getHouseId() == static_cast<uint32_t>(100 + kAreas - 1),
            "Last-duplicate-tile-wins mismatch on overlapping HouseTile (52,50,7)");

    const auto *t_first = m.getTile(Position{53, 50, 7});
    require(t_first && t_first->getItemCount() == 1 &&
                t_first->getItem(0)->getActionId() == 777,
            "Early-only tile (53,50,7) lost during merge");

    const auto *t_last = m.getTile(Position{54, 50, 7});
    require(t_last && t_last->getItemCount() == 1 &&
                t_last->getItem(0)->getActionId() == 888,
            "Late-only tile (54,50,7) lost during merge");

    const auto *t_mid = m.getTile(Position{55, 50, 7});
    require(t_mid && t_mid->getItemCount() == 1 &&
                t_mid->getItem(0)->getActionId() == 2020 &&
                t_mid->getItem(0)->getText() == "MidLate",
            "Mid-stream cross-worker last-tile-wins mismatch at (55,50,7)");

    // Verify shared house_id=500 tile list strictly preserves source-file order
    const auto *h500 = res.map->getHouse(500u);
    require(h500 != nullptr && h500->tiles.size() == static_cast<size_t>(kAreas),
            "Shared house 500 tile count mismatch");
    for (int i = 0; i < kAreas; ++i) {
      const Position expected_pos(40, 32 + i, 7);
      require(h500->tiles[static_cast<size_t>(i)] == expected_pos,
              "Non-deterministic house->tiles ordering across parallel workers");
    }

    // Verify skewed area 0 filler tiles survived
    require(m.getTile(Position{96, 96, 7}) != nullptr &&
                m.getTile(Position{96 + 15, 96 + 12, 7}) != nullptr,
            "Skewed huge TileArea filler tiles missing");
  }

  // Also verify explicit first-non-empty-wins via OtbmReadOptions::rules
  {
    MapEditor::IO::OtbmReadOptions firstWinsOpts;
    firstWinsOpts.client_data = &store;
    auto rules = MapEditor::Domain::resolveFormatRules(MapEditor::Domain::MapFormatProfile{});
    rules.stack_quirks &= ~MapEditor::Domain::StackOrderQuirks::LastDuplicateTileWins;
    firstWinsOpts.rules = rules;

    const auto res = OtbmReader::read(mapPath, firstWinsOpts);
    require(res.success && res.map != nullptr, "First-wins parallel overlap read failed");
    const auto *t_over = res.map->getTile(Position{50, 50, 7});
    require(t_over && t_over->getItemCount() == 1 &&
                t_over->getItem(0)->getActionId() == 1000 &&
                t_over->getItem(0)->getText() == "Area-0",
            "First-non-empty-wins mismatch on overlapping tile (50,50,7)");
    const auto *t_house = res.map->getTile(Position{52, 50, 7});
    require(t_house && t_house->getHouseId() == 100u,
            "First-non-empty-wins mismatch on overlapping HouseTile (52,50,7)");
    const auto *t_mid = res.map->getTile(Position{55, 50, 7});
    require(t_mid && t_mid->getItemCount() == 1 &&
                t_mid->getItem(0)->getActionId() == 1010 &&
                t_mid->getItem(0)->getText() == "MidEarly",
            "First-non-empty-wins mismatch at (55,50,7)");
  }

  // Verify boundary TileArea counts around the 16-area parallel threshold (0, 15, 16)
  for (int area_count : {0, 15, 16}) {
    const fs::path bpath =
        tempDir / ("boundary_" + std::to_string(area_count) + ".otbm");
    {
      NodeFileWriteHandle w(bpath, "OTBM");
      require(w.isOk(), "Failed to open boundary OTBM for write");
      w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
      w.writeU32(static_cast<uint32_t>(OtbmVersion::V2));
      w.writeU16(128);
      w.writeU16(128);
      w.writeU32(3);
      w.writeU32(57);
      w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
      for (int i = 0; i < area_count; ++i) {
        w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
        w.writeU16(32);
        w.writeU16(32);
        w.writeU8(7);
        w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
        w.writeU8(1);
        w.writeU8(1);
        w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
        w.writeU16(100);
        w.startNode(static_cast<uint8_t>(OtbmNode::Item));
        w.writeU16(200);
        w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId));
        w.writeU16(static_cast<uint16_t>(3000 + i));
        w.endNode();
        w.endNode();
        w.endNode();
      }
      w.endNode();
      w.endNode();
      w.close();
      require(w.isOk(), "Failed to write boundary OTBM");
    }
    const auto res = OtbmReader::read(bpath, &store);
    require(res.success && res.map != nullptr,
            "Boundary OTBM read failed");
    if (area_count == 0) {
      require(res.map->getTileCount() == 0, "Expected 0 tiles for empty OTBM");
    } else {
      const auto *t = res.map->getTile(Position{33, 33, 7});
      require(t && t->getItemCount() == 1 &&
                  t->getItem(0)->getActionId() ==
                      static_cast<uint16_t>(3000 + area_count - 1),
              "Boundary OTBM last-duplicate-tile-wins mismatch");
    }
  }

  fs::remove_all(tempDir, ec);
}

void testSaveConvertedCopyRoundTrip() {
  using MapEditor::Domain::House;
  using MapEditor::Domain::MapFormatProfile;
  using MapEditor::Domain::OtbmVersion;
  using MapEditor::Domain::ServerFamily;
  using MapEditor::Domain::SpawnStorageMode;
  using MapEditor::IO::OtbmConversionMode;
  using MapEditor::Services::ClientDataService;
  using MapEditor::Services::ConvertedCopyOptions;
  using MapEditor::Services::MapSavingService;

  require(MapSavingService::resolveConversionMode(ServerFamily::Tfs,
                                                  ServerFamily::Canary) ==
              OtbmConversionMode::ToClient,
          "TFS -> Canary must convert ServerId -> ClientId");
  require(MapSavingService::resolveConversionMode(ServerFamily::Srv,
                                                  ServerFamily::Canary) ==
              OtbmConversionMode::ToClient,
          "SRV -> Canary must convert ServerId -> ClientId");
  require(MapSavingService::resolveConversionMode(ServerFamily::Canary,
                                                  ServerFamily::Tfs) ==
              OtbmConversionMode::ToServer,
          "Canary -> TFS must convert ClientId -> ServerId");
  require(MapSavingService::resolveConversionMode(ServerFamily::Canary,
                                                  ServerFamily::Canary) ==
              OtbmConversionMode::None,
          "Canary -> Canary shares client ID space and must NOT run ID conversion");
  require(MapSavingService::resolveConversionMode(ServerFamily::Tfs,
                                                  ServerFamily::Tfs) ==
              OtbmConversionMode::None,
          "TFS -> TFS must not run ID conversion");
  require(MapSavingService::resolveConversionMode(ServerFamily::Tfs,
                                                  ServerFamily::Srv) ==
              OtbmConversionMode::None,
          "TFS -> SRV must not run ID conversion");

  const fs::path tempDir =
      fs::temp_directory_path() / "tme-save-converted-copy-test";
  std::error_code ec;
  fs::remove_all(tempDir, ec);
  fs::create_directories(tempDir, ec);

  ClientDataService client_data;
  {
    ItemType grass;
    grass.server_id = 100;
    grass.client_id = 3100;
    grass.group = MapEditor::Domain::ItemGroup::Ground;
    grass.name = "grass";

    ItemType sign;
    sign.server_id = 200;
    sign.client_id = 3200;
    sign.name = "sign";

    ItemType vial;
    vial.server_id = 2006;
    vial.client_id = 2874;
    vial.group = MapEditor::Domain::ItemGroup::Fluid;
    vial.name = "vial";

    ItemType podium;
    podium.server_id = 35100;
    podium.client_id = 35100;
    podium.item_type = MapEditor::Domain::ItemTypeEnum::Podium;
    podium.name = "podium";

    client_data.getMutableItemDefinitionStore().setItems(
        {grass, sign, vial, podium});
  }

  ChunkedMap source_map;
  source_map.createNew(64, 64, 1098,
                       MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3), 3,
                       57, "TFS Source Map");
  MapFormatProfile src_profile;
  src_profile.server_family = ServerFamily::Tfs;
  src_profile.otbm_version = OtbmVersion::V3;
  src_profile.compress_gzip = false;
  src_profile.spawn_mode = SpawnStorageMode::Unified;
  src_profile.spawn_codec_id =
      std::string(MapEditor::Domain::SpawnCodecs::kTfsUnified);
  source_map.setFormatProfile(src_profile);
  source_map.setHouseFile("original-house.xml");
  source_map.setSpawnFile("original-spawn.xml");

  auto house = std::make_unique<House>(42);
  house->name = "Converted Copy House";
  house->entry_position = Position{10, 10, 7};
  house->town_id = 1;
  house->addTile(Position{10, 10, 7});
  source_map.addHouse(std::move(house));

  auto *tile = source_map.getOrCreateTile(Position{10, 10, 7});
  tile->setHouseId(42);
  auto ground_item = std::make_unique<Item>(100);
  ground_item->setType(client_data.getItemTypeByServerId(100));
  tile->setGround(std::move(ground_item));
  auto sign_item = std::make_unique<Item>(200);
  sign_item->setType(client_data.getItemTypeByServerId(200));
  sign_item->setDescription("Preserved as native Desc");
  tile->addItem(std::move(sign_item));
  auto vial_item = std::make_unique<Item>(2006, 2); // TFS Blood = 2 -> Canary Blood = 5
  vial_item->setType(client_data.getItemTypeByServerId(2006));
  tile->addItem(std::move(vial_item));

  MapFormatProfile target_profile;
  target_profile.server_family = ServerFamily::Canary;
  target_profile.otbm_version = OtbmVersion::V5;
  target_profile.compress_gzip = true;
  target_profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  target_profile.spawn_codec_id =
      std::string(MapEditor::Domain::SpawnCodecs::kCanarySplit);
  target_profile.fluid_mapping = MapEditor::Domain::FluidMapping::Canary;

  const fs::path converted_path = tempDir / "converted_canary.otbm";
  MapSavingService saver(&client_data);
  const auto save_res = saver.saveConvertedCopy(
      converted_path, source_map,
      ConvertedCopyOptions{
          .target_profile = target_profile,
          .target_items_major = 4,
          .target_items_minor = 4,
          .conversion_mode = MapSavingService::resolveConversionMode(
              src_profile.server_family, target_profile.server_family),
          .remap_fluid_subtypes = true,
      });
  require(save_res.success, "saveConvertedCopy failed");
  require(save_res.items_converted >= 3,
          "saveConvertedCopy should convert ground + sign + vial IDs");
  require(save_res.items_skipped == 0,
          "saveConvertedCopy should not skip mapped items");

  // Source map must remain completely untouched (including fluid subtype = 2).
  require(source_map.getFormatProfile().server_family == ServerFamily::Tfs,
          "Source map family was mutated");
  require(!source_map.isCompressed(), "Source map GZIP flag was mutated");
  require(source_map.getHouseFile() == "original-house.xml",
          "Source map house file was mutated");
  require(source_map.getSpawnFile() == "original-spawn.xml",
          "Source map spawn file was mutated");
  require(source_map.getTile(Position{10, 10, 7})->getGround()->getServerId() ==
              100,
          "Source map ground ID was mutated");
  require(source_map.getTile(Position{10, 10, 7})->getItem(1)->getSubtype() == 2,
          "Source map fluid subtype was mutated during converted copy");

  // Fresh sidecar filenames derived from output stem, never clobbering source.
  require(fs::exists(tempDir / "converted_canary-house.xml"),
          "Converted copy house sidecar missing");
  require(!fs::exists(tempDir / "original-house.xml"),
          "Converted copy leaked source house sidecar name");

  // Verify written OTBM header, compression, converted IDs, AttrMap desc & remapped fluid.
  ItemDefinitionStore canary_store;
  {
    ItemType c_grass;
    c_grass.server_id = 3100;
    c_grass.client_id = 3100;
    c_grass.group = MapEditor::Domain::ItemGroup::Ground;
    ItemType c_sign;
    c_sign.server_id = 3200;
    c_sign.client_id = 3200;
    ItemType c_vial;
    c_vial.server_id = 2874;
    c_vial.client_id = 2874;
    c_vial.group = MapEditor::Domain::ItemGroup::Fluid;
    canary_store.setItems({c_grass, c_sign, c_vial});
  }
  MapEditor::IO::OtbmReadOptions read_opts;
  read_opts.client_data = &canary_store;
  read_opts.rules = MapEditor::Domain::resolveFormatRules(target_profile,
                                                          nullptr, 4, 4);
  const auto read_res = OtbmReader::read(converted_path, read_opts);
  require(read_res.success && read_res.map != nullptr,
          "Failed to read back converted copy");
  require(read_res.map->isCompressed(),
          "Converted copy should be GZIP-compressed");
  require(read_res.map->getVersion().otbm_version ==
              MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V5),
          "Converted copy OTBM version mismatch");
  require(read_res.map->getVersion().items_major_version == 4 &&
              read_res.map->getVersion().items_minor_version == 4,
          "Converted copy header items version mismatch");
  require(read_res.map->getHouseFile() == "converted_canary-house.xml",
          "Converted copy EXT_HOUSE_FILE header mismatch");

  const auto *out_tile = read_res.map->getTile(Position{10, 10, 7});
  require(out_tile && out_tile->getGround() &&
              out_tile->getGround()->getServerId() == 3100,
          "Converted ground ID mismatch");
  require(out_tile->getItemCount() == 2 &&
              out_tile->getItem(0)->getServerId() == 3200 &&
              out_tile->getItem(1)->getServerId() == 2874,
          "Converted item IDs mismatch");
  require(out_tile->getItem(0)->getDescription() == "Preserved as native Desc",
          "Converted item native Desc not preserved");
  const uint16_t expected_canary_blood = MapEditor::Domain::translateFluidId(
      2u, MapEditor::Domain::FluidMapping::Tfs,
      MapEditor::Domain::FluidMapping::Canary);
  require(out_tile->getItem(1)->getSubtype() == expected_canary_blood,
          "Converted copy did not remap fluid subtype on-the-fly");

  // Cross-family ClientVersion guard: Canary 15.25 client must NOT leak
  // client_ver=1525 >= 1097 into a TFS 8.60 (items 3.20) converted copy.
  MapEditor::Domain::ClientVersion canary_cv(1u, 1525u, "Canary 15.25", 0u);
  canary_cv.setDataSource(MapEditor::Domain::ItemDataSource::Protobuf);
  ChunkedMap canary_src;
  canary_src.createNew(32, 32, 1525,
                       MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  canary_src.setFormatProfile(target_profile);
  auto *ct = canary_src.getOrCreateTile(Position{5, 5, 7});
  auto c_ground = std::make_unique<Item>(3100);
  c_ground->setType(canary_store.getItemTypeByServerId(3100));
  ct->setGround(std::move(c_ground));
  auto c_pod = std::make_unique<Item>(35100);
  c_pod->setType(client_data.getItemTypeByServerId(35100));
  c_pod->setPodiumData(MapEditor::Domain::PodiumData{
      .direction = 2u, .look_type = 128u});
  ct->addItem(std::move(c_pod));

  MapFormatProfile tfs860_profile;
  tfs860_profile.server_family = ServerFamily::Tfs;
  tfs860_profile.otbm_version = OtbmVersion::V3;
  const fs::path tfs860_path = tempDir / "converted_tfs860.otbm";
  const auto tfs860_res = saver.saveConvertedCopy(
      tfs860_path, canary_src,
      ConvertedCopyOptions{
          .target_profile = tfs860_profile,
          .target_items_major = 3,
          .target_items_minor = 20,
          .client_version = &canary_cv,
          .conversion_mode = OtbmConversionMode::ToServer,
      });
  require(tfs860_res.success &&
              tfs860_res.diagnostics.omitted_incompatible_item_attrs >= 1u,
          "TFS 8.60 converted copy must omit PodiumOutfit (40) even with Canary 15.25 ClientVersion");
  const auto tfs860_read = OtbmReader::read(tfs860_path, &client_data.getItemDefinitionStore());
  require(tfs860_read.success && tfs860_read.map != nullptr &&
              tfs860_read.map->getTile(Position{5, 5, 7}) != nullptr &&
              tfs860_read.map->getTile(Position{5, 5, 7})->getItemCount() == 1 &&
              !tfs860_read.map->getTile(Position{5, 5, 7})->getItem(0)->hasPodiumOutfit(),
          "TFS 8.60 converted copy must not contain PodiumOutfit on disk");

  // Zone-system enable -> paint -> disable -> save (omits zones) -> Undo (restores zones)
  ChunkedMap zmap;
  zmap.createNew(32, 32, 1098,
                 MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  zmap.setFormatProfile(src_profile);
  zmap.getOrCreateTile(Position{6, 6, 7})->setGround(std::make_unique<Item>(100));
  require(zmap.getZoneStore() == nullptr, "TFS map without zones starts with null store");

  MapEditor::Domain::History::HistoryManager hist;
  auto enable_edit =
      MapEditor::Services::Properties::MapPropertyService::readMapProperties(zmap);
  enable_edit.zone_system_id = std::string(MapEditor::Domain::ZoneSystems::kTfs);
  const auto enable_plan =
      MapEditor::Services::Properties::MapPropertyService::planMapProperties(
          zmap, enable_edit);
  require(MapEditor::Services::Properties::MapPropertyService::applyMapProperties(
              zmap, &hist, enable_plan,
              MapEditor::Services::Properties::MapPropertyApplyOptions{})
                  .properties_applied &&
              zmap.getTfsZoneStore() != nullptr,
          "Enabling TFS zones in MapProperties must instantiate TfsZoneStore");
  zmap.getTfsZoneStore()->addZoneId(Position{6, 6, 7}, 7u);

  auto disable_edit =
      MapEditor::Services::Properties::MapPropertyService::readMapProperties(zmap);
  disable_edit.zone_system_id.clear();
  const auto disable_plan =
      MapEditor::Services::Properties::MapPropertyService::planMapProperties(
          zmap, disable_edit);
  require(MapEditor::Services::Properties::MapPropertyService::applyMapProperties(
              zmap, &hist, disable_plan,
              MapEditor::Services::Properties::MapPropertyApplyOptions{})
                  .properties_applied &&
              zmap.getTfsZoneStore() != nullptr &&
              !zmap.getTfsZoneStore()->empty(),
          "Disabling zones must preserve non-empty zone_store_ in memory for Undo");

  const fs::path disabled_zones_path = tempDir / "disabled_zones.otbm";
  const auto disabled_save = saver.save(disabled_zones_path, zmap);
  require(disabled_save.success, "Saving map with disabled zones failed");
  const auto disabled_read = OtbmReader::read(
      disabled_zones_path, &client_data.getItemDefinitionStore());
  require(disabled_read.success && disabled_read.map != nullptr &&
              (disabled_read.map->getTfsZoneStore() == nullptr ||
               !disabled_read.map->getTfsZoneStore()->hasDataAt(Position{6, 6, 7})),
          "MapSavingService::save must omit disabled zones on disk");

  require(!hist.undo(&zmap, &client_data.getItemDefinitionStore(), nullptr).empty() &&
              zmap.getFormatProfile().zone_system_id ==
                  MapEditor::Domain::ZoneSystems::kTfs &&
              zmap.getTfsZoneStore() != nullptr &&
              zmap.getTfsZoneStore()->hasDataAt(Position{6, 6, 7}),
          "Undo after disabling zones must restore zone_system_id and painted zones");
  const fs::path restored_zones_path = tempDir / "restored_zones.otbm";
  require(saver.save(restored_zones_path, zmap).success,
          "Saving map after Undo zone restore failed");
  const auto restored_read = OtbmReader::read(
      restored_zones_path, &client_data.getItemDefinitionStore());
  require(restored_read.success && restored_read.map != nullptr &&
              restored_read.map->getTfsZoneStore() != nullptr &&
              restored_read.map->getTfsZoneStore()->hasDataAt(Position{6, 6, 7}),
          "Restored TFS zones must serialize back to disk after Undo");

  fs::remove_all(tempDir, ec);
}

void testClientAlignedHeaderAndRequiredSidecars() {
  using MapEditor::Domain::ClientVersion;
  using MapEditor::Domain::FormatDetectionSource;
  using MapEditor::Domain::ItemDataSource;
  using MapEditor::Domain::MapFormatProfile;
  using MapEditor::Domain::OtbmVersion;
  using MapEditor::Domain::ServerFamily;
  using MapEditor::Domain::SpawnStorageMode;
  using MapEditor::Services::MapSaveOptions;
  using MapEditor::Services::MapSavingService;

  const fs::path tempDir =
      fs::temp_directory_path() / "tme-client-aligned-header-sidecars-test";
  std::error_code ec;
  fs::remove_all(tempDir, ec);
  fs::create_directories(tempDir, ec);

  ClientVersion cv1098(1u, 1098u, "10.98", 57u);
  cv1098.setOtbMajor(3u);
  cv1098.setDataSource(ItemDataSource::OTB);
  cv1098.setMapVersionsSupported(
      {MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3)});

  // 1a) syncMapHeaderToLoadedClient upgrades Force-Loaded 8.00 (V2 / 2.7) to
  //     10.98 (V3 / 3.57) while preserving per-map flags & sidecar names.
  ChunkedMap synced;
  synced.createNew(64, 64, 800u,
                   MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V2), 2u, 7u,
                   "Old800");
  MapFormatProfile old_prof = synced.getFormatProfile();
  old_prof.source = FormatDetectionSource::DetectedFromFile;
  old_prof.otbm_version = OtbmVersion::V2;
  old_prof.zone_system_id = std::string(MapEditor::Domain::ZoneSystems::kTfs);
  old_prof.fluid_mapping = MapEditor::Domain::FluidMapping::Srv;
  synced.setFormatProfile(old_prof);
  synced.setHouseFile("keep-house.xml");
  synced.setSpawnFile("keep-spawn.xml");

  const auto sync_res =
      MapSavingService::syncMapHeaderToLoadedClient(synced, cv1098);
  require(sync_res.changed && sync_res.otbm_version == OtbmVersion::V3 &&
              sync_res.items_major == 3u && sync_res.items_minor == 57u &&
              sync_res.client_version == 1098u,
          "syncMapHeaderToLoadedClient must upgrade 8.00 V2/2.7 to 10.98 V3/3.57");
  require(synced.getVersion().otbm_version ==
              MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3) &&
              synced.getVersion().items_major_version == 3u &&
              synced.getVersion().items_minor_version == 57u &&
              synced.getVersion().client_version == 1098u &&
              synced.getFormatProfile().otbm_version == OtbmVersion::V3 &&
              synced.getFormatProfile().zone_system_id ==
                  MapEditor::Domain::ZoneSystems::kTfs &&
              synced.getFormatProfile().fluid_mapping ==
                  MapEditor::Domain::FluidMapping::Srv &&
              synced.getHouseFile() == "keep-house.xml" &&
              synced.getSpawnFile() == "keep-spawn.xml",
          "syncMapHeaderToLoadedClient must preserve per-map profile axes and sidecars");

  // 1b) Direct save() also upgrades disk OTBM header & in-memory ChunkedMap.
  ChunkedMap unsynced;
  unsynced.createNew(64, 64, 800u,
                     MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V2), 2u,
                     7u, "DirectSave800");
  MapFormatProfile uprof = unsynced.getFormatProfile();
  uprof.source = FormatDetectionSource::DetectedFromFile;
  uprof.otbm_version = OtbmVersion::V2;
  unsynced.setFormatProfile(uprof);
  unsynced.getOrCreateTile(Position{10, 10, 7})
      ->setGround(std::make_unique<Item>(100));

  MapSavingService saver;
  const fs::path upgraded_path = tempDir / "upgraded_800.otbm";
  const auto save_res =
      saver.save(upgraded_path, unsynced,
                 MapSaveOptions{.client_version = &cv1098});
  require(save_res.success && save_res.applied_header_version.changed,
          "save() on 8.00 under 10.98 must succeed and flag header changed");
  const auto upgraded_hdr = OtbmReader::readHeader(upgraded_path);
  require(upgraded_hdr.success &&
              upgraded_hdr.version.otbm_version ==
                  MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3) &&
              upgraded_hdr.version.client_version_major == 3u &&
              upgraded_hdr.version.client_version_minor == 57u,
          "Saved 8.00 map under 10.98 must write OTBM v3 / 3.57 on disk");
  require(unsynced.getVersion().otbm_version ==
              MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3) &&
              unsynced.getVersion().items_major_version == 3u &&
              unsynced.getVersion().items_minor_version == 57u &&
              unsynced.getVersion().client_version == 1098u,
          "save() must update in-memory ChunkedMap header to V3 / 3.57 / 1098");

  // 2) Native 10.98 OTBM v2 / 3.57 preserves V2 when client supports V2.
  ClientVersion cv1098_multi = cv1098;
  cv1098_multi.setMapVersionsSupported(
      {MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V2),
       MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3)});
  ChunkedMap native_v2;
  native_v2.createNew(64, 64, 1098u,
                      MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V2), 3u,
                      57u, "Native1098V2");
  MapFormatProfile v2prof = native_v2.getFormatProfile();
  v2prof.source = FormatDetectionSource::DetectedFromFile;
  v2prof.otbm_version = OtbmVersion::V2;
  native_v2.setFormatProfile(v2prof);
  const fs::path native_v2_path = tempDir / "native_1098_v2.otbm";
  const auto v2_res = saver.save(
      native_v2_path, native_v2, MapSaveOptions{.client_version = &cv1098_multi});
  require(v2_res.success && !v2_res.applied_header_version.changed,
          "Native 10.98 OTBM v2 / 3.57 must stay unchanged under V2-capable 10.98 client");
  const auto v2_hdr = OtbmReader::readHeader(native_v2_path);
  require(v2_hdr.success &&
              v2_hdr.version.otbm_version ==
                  MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V2),
          "Native 10.98 OTBM v2 / 3.57 must preserve V2 on disk");

  // 3) Regular Save on empty TFS map writes -house.xml + -spawn.xml, NO -zones.xml.
  ChunkedMap empty_tfs;
  empty_tfs.createNew(32, 32, 1098u,
                      MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3), 3u,
                      57u, "EmptyTfs");
  const fs::path tfs_path = tempDir / "empty_tfs.otbm";
  const auto tfs_res = saver.save(tfs_path, empty_tfs, MapSaveOptions{});
  require(tfs_res.success && fs::exists(tempDir / "empty_tfs-house.xml") &&
              fs::exists(tempDir / "empty_tfs-spawn.xml") &&
              !fs::exists(tempDir / "empty_tfs-zones.xml"),
          "Regular Save on empty TFS must emit -house.xml and -spawn.xml without -zones.xml");

  // 4) Regular Save on empty Canary map writes -house.xml + -monster.xml + -npc.xml.
  ChunkedMap empty_canary;
  empty_canary.createNew(32, 32, 1525u,
                         MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V5),
                         4u, 4u, "EmptyCanary");
  MapFormatProfile cprof;
  cprof.server_family = ServerFamily::Canary;
  cprof.otbm_version = OtbmVersion::V5;
  cprof.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  cprof.spawn_codec_id =
      std::string(MapEditor::Domain::SpawnCodecs::kCanarySplit);
  empty_canary.setFormatProfile(cprof);
  const fs::path canary_path = tempDir / "empty_canary.otbm";
  const auto canary_res =
      saver.save(canary_path, empty_canary, MapSaveOptions{});
  require(canary_res.success &&
              fs::exists(tempDir / "empty_canary-house.xml") &&
              fs::exists(tempDir / "empty_canary-monster.xml") &&
              fs::exists(tempDir / "empty_canary-npc.xml") &&
              !fs::exists(tempDir / "empty_canary-zones.xml"),
          "Regular Save on empty Canary must emit -house.xml, -monster.xml, -npc.xml and no -zones.xml when zones disabled");

  fs::remove_all(tempDir, ec);
}

} // namespace

TME_TEST_MAIN(OtbmRoundTripTests) {
  try {
    testOtbmRoundTrip();
    testParallelOverlappingTileAreaDeterminism();
    testSaveConvertedCopyRoundTrip();
    testClientAlignedHeaderAndRequiredSidecars();
    std::cout << "OtbmRoundTripTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmRoundTripTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
