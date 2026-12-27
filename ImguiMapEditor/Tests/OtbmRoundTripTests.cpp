#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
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

} // namespace

int main() {
  try {
    testOtbmRoundTrip();
    testParallelOverlappingTileAreaDeterminism();
    std::cout << "OtbmRoundTripTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmRoundTripTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
