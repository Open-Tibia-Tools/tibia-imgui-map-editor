#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>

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
                                          MapEditor::IO::OtbmVersion::V2, &store);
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

} // namespace

int main() {
  try {
    testOtbmRoundTrip();
    std::cout << "OtbmRoundTripTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmRoundTripTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
