#pragma once

#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OtbmDataTypes.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/HouseXmlReader.h"
#include "IO/HouseXmlWriter.h"
#include "IO/NodeFileReader.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Utils/PathUtf8.h"
#include "IO/WaypointXmlReader.h"
#include "IO/WaypointXmlWriter.h"
#include "OtbmParityRegressionHelpers.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapSavingService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace OtbmParityTest {

using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

inline MapEditor::AppLogic::MapLoadingResult loadOtbmUnified(
    const MapEditor::AppLogic::MapLoadingService &loader,
    const std::filesystem::path &path, ClientDataService *client_data) {
  auto plan = loader.prepareOtbmPlan(path, 0u, client_data, false);
  if (!plan.ok) {
    MapEditor::AppLogic::MapLoadingResult err;
    err.error = std::move(plan.error);
    return err;
  }
  MapEditor::Core::ScopedOwner owner;
  MapEditor::AppLogic::MapLoadingResult result;
  bool finished = false;
  MapEditor::AppLogic::OperationCoordinator coord;
  require(loader.startOtbmLoad(
              coord, owner.token(), nullptr, std::move(plan), client_data,
              [&](MapEditor::AppLogic::MapLoadingResult r) {
                result = std::move(r);
                finished = true;
              }),
          "startOtbmLoad failed");
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(finished && !coord.isRunning(), "Unified OTBM load timed out");
  return result;
}

inline void testHouseXmlEscapingAndStats(const fs::path &dir,
                                         const ItemDefinitionStore &store) {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const std::string tricky = "Bob's \"A&B\" <House>";
  auto h1 = std::make_unique<House>(1);
  h1->name = tricky;
  h1->town_id = 0; // must be preserved with warning
  h1->rent = 1234;
  h1->client_id = 77;
  h1->beds = 3;
  h1->entry_position = Position{10, 10, 7};
  map.addHouse(std::move(h1));

  auto h2 = std::make_unique<House>(2);
  h2->name = "Second";
  h2->town_id = 1;
  map.addHouse(std::move(h2));

  // Two walkable house tiles (one added twice) + one blocking tile -> size == 2
  auto addH = [&](const Position &pos, bool blocking) {
    auto *t = map.getOrCreateTile(pos);
    auto g = std::make_unique<Item>(100);
    g->setType(store.getItemTypeByServerId(100));
    t->setGround(std::move(g));
    if (blocking) {
      auto b = std::make_unique<Item>(204);
      b->setType(store.getItemTypeByServerId(204));
      t->addItem(std::move(b));
    }
    t->setHouseId(1);
    map.addHouseTile(1, pos);
  };
  addH(Position{10, 10, 7}, false);
  map.addHouseTile(1, Position{10, 10, 7}); // dup ignored
  addH(Position{11, 10, 7}, false);
  addH(Position{12, 10, 7}, true);
  // Give house 2 one real tile so default P0-09 0-tile omission retains it.
  {
    auto *t2 = map.getOrCreateTile(Position{15, 10, 7});
    auto g2 = std::make_unique<Item>(100);
    g2->setType(store.getItemTypeByServerId(100));
    t2->setGround(std::move(g2));
    t2->setHouseId(2);
    map.addHouseTile(2, Position{15, 10, 7});
  }

  const fs::path hx = dir / "houses.xml";
  std::string err;
  require(HouseXmlWriter::write(hx, map, &err), "HouseXmlWriter failed: " + err);
  const auto xmlBytes = readBytes(hx);
  const std::string xmlText(xmlBytes.begin(), xmlBytes.end());
  require(xmlText.find("size=\"2\"") != std::string::npos,
          "House size must count unique non-blocking tiles (expected 2)");

  ChunkedMap loaded;
  loaded.getOrCreateTile(Position{10, 10, 7});
  const auto hr = HouseXmlReader::read(hx, loaded);
  require(hr.success && hr.houses_loaded == 2, "HouseXmlReader must load both houses");
  const House *lh1 = loaded.getHouse(1);
  require(lh1 && lh1->name == tricky && lh1->town_id == 0 && lh1->client_id == 77 &&
              lh1->beds == 3 && loaded.getHouse(2) != nullptr,
          "House XML escaping/townid=0/clientid/beds round-trip failed");
}

inline void testWaypointsAndV5EmptyNode(const fs::path &dir,
                                        const ItemDefinitionStore &store) {
  ChunkedMap map;
  map.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57);
  map.addWaypoint("North", Position{10, 10, 7});
  map.addWaypoint("South", Position{10, 10, 7}); // same coord allowed
  map.addWaypoint("north", Position{12, 12, 7}); // case-sensitive distinct waypoint (P1-16)
  map.addWaypoint("North", Position{10, 10, 7}); // exact-case upsert
  require(map.getWaypoints().size() == 3 &&
              map.getWaypointByName("North") != nullptr &&
              map.getWaypointByName("north") != nullptr &&
              map.getWaypointByName("South") != nullptr,
          "Waypoints must allow same coord and preserve distinct-case names (P1-16)");

  // V1/V2 skips inline OTBM_WAYPOINTS with unsupported_version_warning
  const auto wV2 = OtbmWriter::write(dir / "wp_v2.otbm", map, OtbmVersion::V2, &store,
                                     OtbmConversionMode::None, OtbmWriteTarget::Otbm);
  require(wV2.success && wV2.unsupported_version_warning && !wV2.warnings.empty(),
          "V2 inline waypoints must set unsupported_version_warning");

  // V5 always emits empty OTBM_WAYPOINTS (node 15)
  ChunkedMap emptyV5;
  emptyV5.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  const fs::path v5p = dir / "wp_v5_empty.otbm";
  require(OtbmWriter::write(v5p, emptyV5, OtbmVersion::V5, &store).success, "V5 empty wp write failed");
  require(containsSubseq(readBytes(v5p), {0xFE, 0x0F, 0xFF}),
          "V5 must always emit empty OTBM_WAYPOINTS node");

  // MapSavingService writes inline OTBM waypoints by default; clearing removes them cleanly
  const fs::path wpDir = dir / "wp_inline";
  fs::create_directories(wpDir);
  MapSavingService saver(nullptr);
  const fs::path wpPath = wpDir / "world.otbm";
  require(saver.save(wpPath, map).success, "Save inline waypoints failed");
  const auto rInline = OtbmReader::read(wpPath, &store);
  require(rInline.success && rInline.map && rInline.map->getWaypoints().size() == 3,
          "Default MapSavingService must write inline waypoints");

  while (!map.getWaypoints().empty()) {
    map.removeWaypointByName(map.getWaypoints().back().name);
  }
  require(saver.save(wpPath, map).success, "Re-save cleared waypoints failed");
  const auto rCleared = OtbmReader::read(wpPath, &store);
  require(rCleared.success && rCleared.map && rCleared.map->getWaypoints().empty(),
          "Clearing waypoints must persist empty waypoints on re-save");

  // Plural -waypoints.xml fallback via MapLoadingService
  const fs::path fbDir = dir / "wp_fallback";
  fs::create_directories(fbDir);
  ChunkedMap fbMap;
  fbMap.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
  const fs::path fbOtbm = fbDir / "fb.otbm";
  require(OtbmWriter::write(fbOtbm, fbMap, OtbmVersion::V2, &store).success, "fb write failed");
  writeText(fbDir / "fb-waypoints.xml",
            R"(<waypoints><waypoint name="Legacy" x="15" y="16" z="7"/></waypoints>)");

  ClientVersionRegistry cvReg;
  ViewSettings vs;
  MapEditor::Brushes::BrushRegistry brushReg;
  TilesetService ts(brushReg);
  MapEditor::AppLogic::MapLoadingService loader(cvReg, brushReg, ts);
  ClientDataService cd;
  cd.getItemTypes() = store.getItemTypes();
  cd.rebuildItemIndexes();
  const auto lr = loadOtbmUnified(loader, fbOtbm, &cd);
  require(lr.success && lr.map && lr.map->getWaypointByName("Legacy") != nullptr,
          "Plural -waypoints.xml fallback failed in MapLoadingService");
}

inline void testUtf8SubdirMixedSpawnAndRollback(const fs::path &dir,
                                               const ItemDefinitionStore &store) {
  // Windows UTF-8 sidecar path ("măp-house.xml" encoded as UTF-8 bytes)
  const std::string utf8Stem = "\x6d\xc4\x83\x70";
  const fs::path utf8Dir = dir / "utf8_sidecar";
  fs::create_directories(utf8Dir);
  const fs::path utf8Otbm = utf8Dir / MapEditor::Utils::toUtf8Path(utf8Stem + ".otbm");
  ChunkedMap umap;
  umap.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57);
  auto uh = std::make_unique<House>(5);
  uh->name = "Utf8Home";
  uh->town_id = 1;
  umap.addHouse(std::move(uh));
  MapSavingService saver(nullptr, nullptr);
  require(saver.save(utf8Otbm, umap).success, "UTF-8 sidecar save failed");
  require(umap.getHouseFile() == utf8Stem + "-house.xml" &&
              fs::exists(utf8Dir / MapEditor::Utils::toUtf8Path(utf8Stem + "-house.xml")),
          "UTF-8 EXT_HOUSE_FILE auto-population/write failed");

  // Safe subdir preservation ("sub/world-house.xml" in header AND disk)
  const fs::path subDir = dir / "subdir_save";
  fs::create_directories(subDir);
  ChunkedMap smap;
  smap.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57);
  smap.setHouseFile("sub/world-house.xml");
  auto sh = std::make_unique<House>(9);
  sh->name = "SubHouse";
  sh->town_id = 1;
  smap.addHouse(std::move(sh));
  const fs::path subOtbm = subDir / "world.otbm";
  require(saver.save(subOtbm, smap).success, "Subdir sidecar save failed");
  const auto shdr = OtbmReader::readHeader(subOtbm);
  require(shdr.success && shdr.house_file == "sub/world-house.xml" &&
              fs::exists(subDir / "sub" / "world-house.xml"),
          "Safe subdir sidecar must be preserved in header and on disk");

  // V5 mixed -spawn.xml + empty -npc.xml keeps NPCs
  const fs::path mixDir = dir / "v5_mixed_spawn";
  fs::create_directories(mixDir);
  ChunkedMap mmap;
  mmap.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  mmap.setSpawnFile("mix-spawn.xml");
  mmap.setNpcFile("mix-npc.xml");
  const fs::path mixOtbm = mixDir / "mix.otbm";
  require(OtbmWriter::write(mixOtbm, mmap, OtbmVersion::V5, &store).success, "mix write failed");
  writeText(mixDir / "mix-npc.xml", R"(<npcs/>)");
  writeText(mixDir / "mix-spawn.xml",
            R"(<spawns><spawn centerx="20" centery="20" centerz="7" radius="2"><npc name="Sam" x="0" y="0" z="7" spawntime="60"/></spawn></spawns>)");
  ClientVersionRegistry cvReg;
  ViewSettings vs;
  MapEditor::Brushes::BrushRegistry brushReg;
  TilesetService ts(brushReg);
  MapEditor::AppLogic::MapLoadingService loader(cvReg, brushReg, ts);
  ClientDataService cd;
  cd.getItemTypes() = store.getItemTypes();
  cd.rebuildItemIndexes();
  const auto mixRes = loadOtbmUnified(loader, mixOtbm, &cd);
  require(mixRes.success && mixRes.map &&
              mixRes.map->getTile(Position{20, 20, 7}) &&
              mixRes.map->getTile(Position{20, 20, 7})->hasCreature() &&
              mixRes.map->getTile(Position{20, 20, 7})->getCreature()->is_npc,
          "V5 mixed -spawn.xml + empty -npc.xml must keep NPCs");

  // Atomic save transaction rollback: replace -house.xml with a directory -> original .otbm intact
  const fs::path rbDir = dir / "atomic_rollback";
  fs::create_directories(rbDir);
  const fs::path rbOtbm = rbDir / "rb.otbm";
  ChunkedMap rbOrig;
  rbOrig.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57, "ORIG");
  require(OtbmWriter::write(rbOtbm, rbOrig, OtbmVersion::V3, &store).success, "rbOrig write failed");
  const auto origBytes = readBytes(rbOtbm);
  fs::create_directories(rbDir / "rb-house.xml"); // force house commit failure
  ChunkedMap rbNew;
  rbNew.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57, "NEW");
  rbNew.setHouseFile("rb-house.xml");
  auto rbh = std::make_unique<House>(1);
  rbh->name = "Fail";
  rbNew.addHouse(std::move(rbh));
  const auto failRes = saver.save(rbOtbm, rbNew);
  require(!failRes.success, "Save must fail when -house.xml target is a directory");
  require(readBytes(rbOtbm) == origBytes, "Atomic rollback must keep original .otbm bytes intact");
}

inline void testFramingHeaderMagicCancelAndGzip(const fs::path &dir,
                                                const ItemDefinitionStore &store) {
  // Framing / truncation failures -> success == false
  auto expectFail = [&](const std::string &name, const std::vector<uint8_t> &raw, bool headerOnly = false) {
    const fs::path fp = dir / name;
    writeBytes(fp, raw);
    const bool ok = headerOnly ? OtbmReader::readHeader(fp).success : OtbmReader::read(fp, &store).success;
    require(!ok, "Malformed OTBM must fail: " + name);
  };
  expectFail("no_close.otbm", {'O','T','B','M', 0xFE, 0x00, 0,0,0,0, 64,0, 64,0, 3,0,0,0, 57,0,0,0});
  expectFail("trunc_towns.otbm", {'O','T','B','M', 0xFE, 0x00, 1,0,0,0, 64,0, 64,0, 3,0,0,0, 57,0,0,0,
                                  0xFE, 0x02, 0xFE, 0x0C, 0xFE, 0x0D, 1,0,0,0});
  expectFail("trunc_unk_child.otbm", {'O','T','B','M', 0xFE, 0x00, 1,0,0,0, 64,0, 64,0, 3,0,0,0, 57,0,0,0,
                                      0xFE, 0x02, 0xFE, 0x1E, 0x01, 0x02});
  expectFail("trunc_tile_hdr.otbm", {'O','T','B','M', 0xFE, 0x00, 1,0,0,0, 64,0, 64,0, 3,0,0,0, 57,0,0,0,
                                     0xFE, 0x02, 0xFE, 0x04, 10,0, 10,0, 7, 0xFE, 0x05, 1});
  expectFail("wrong_mapdata.otbm", {'O','T','B','M', 0xFE, 0x00, 1,0,0,0, 64,0, 64,0, 3,0,0,0, 57,0,0,0,
                                    0xFE, 0x04, 10,0, 10,0, 7, 0xFF, 0xFF}, true);

  // Empty MemoryNodeFileReadHandle -> non-None error
  MemoryNodeFileReadHandle memEmpty(nullptr, 0, {"OTBM"});
  require(!memEmpty.isOk() && memEmpty.getErrorCode() != NodeFileError::None,
          "Empty MemoryNodeFileReadHandle must report non-None error");

  // Multiple descriptions, world..v2-spawn.xml, unknown MapData attr warning, raw_version=6
  const fs::path metaP = dir / "meta_v6.otbm";
  {
    NodeFileWriteHandle w(metaP, "OTBM");
    w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
    w.writeU32(6); w.writeU16(64); w.writeU16(64); w.writeU32(3); w.writeU32(57);
    w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Description)); w.writeString("First");
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Description)); w.writeString("Second");
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile)); w.writeString("world..v2-spawn.xml");
    w.writeU8(99); w.writeU8(0x42); // unknown MapData attr
    writeFooter(w);
  }
  const auto mh = OtbmReader::readHeader(metaP);
  require(mh.success && mh.version.raw_version == 6 && mh.version.otbm_version == 6 &&
              mh.version.descriptions == (std::vector<std::string>{"First", "Second"}) &&
              mh.spawn_file == "world..v2-spawn.xml" && !mh.warnings.empty(),
          "Header raw_version=6, multiple descriptions, world..v2-spawn.xml, or warning failed");

  // Streaming gzip S4/S5/S7 (65535-byte escaped 0xFE description) / S8 / S10
  ChunkedMap gzMap;
  gzMap.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  {
    auto prof = gzMap.getFormatProfile();
    prof.compress_gzip = true;
    gzMap.setFormatProfile(prof);
  }
  const std::string escapedDesc(65535, static_cast<char>(0xFE));
  gzMap.addDescription(escapedDesc);
  gzMap.setSpawnFile("world..v2-spawn.xml");
  auto *gt = gzMap.getOrCreateTile(Position{8, 8, 7});
  auto gg = std::make_unique<Item>(100);
  gg->setType(store.getItemTypeByServerId(100));
  gt->setGround(std::move(gg));
  const fs::path gzP = dir / "stream_s7.otbm";
  OtbmWriteOptions gzOpts;
  gzOpts.compress_gzip = true;
  require(OtbmWriter::write(gzP, gzMap, OtbmVersion::V5, &store, OtbmConversionMode::None,
                            OtbmWriteTarget::Otbm, nullptr, gzOpts).success &&
              GzipCodec::isGzipFile(gzP),
          "Streaming gzip write failed");
  const auto gzh = OtbmReader::readHeader(gzP);
  require(gzh.success && gzh.is_compressed && gzh.version.description == escapedDesc &&
              gzh.spawn_file == "world..v2-spawn.xml",
          "Streaming gzip S7 65535-byte 0xFE description header peek failed");
  const auto gzr = OtbmReader::read(gzP, &store);
  require(gzr.success && gzr.map && gzr.map->getDescription() == escapedDesc,
          "Streaming gzip full read failed");

  // use_otb_magic true -> \0\0\0\0, false -> OTBM, is_cancelled aborts cleanly
  OtbmWriteOptions otbOpt, stdOpt, cancelOpt;
  otbOpt.use_otb_magic = true;
  stdOpt.use_otb_magic = false;
  cancelOpt.is_cancelled = []() { return true; };
  const fs::path mOtb = dir / "magic_otb.otbm", mStd = dir / "magic_std.otbm";
  require(OtbmWriter::write(mOtb, gzMap, OtbmVersion::V2, &store, OtbmConversionMode::None,
                            OtbmWriteTarget::Otbm, nullptr, otbOpt).success, "otb magic write failed");
  require(OtbmWriter::write(mStd, gzMap, OtbmVersion::V2, &store, OtbmConversionMode::None,
                            OtbmWriteTarget::Otbm, nullptr, stdOpt).success, "std magic write failed");
  const auto bOtb = readBytes(mOtb), bStd = readBytes(mStd);
  require(bOtb.size() >= 4 && std::string(bOtb.begin(), bOtb.begin() + 4) == std::string(4, '\0'),
          "use_otb_magic=true must write 4 zero bytes");
  require(bStd.size() >= 4 && std::string(bStd.begin(), bStd.begin() + 4) == "OTBM",
          "use_otb_magic=false must write 'OTBM'");
  const auto cr = OtbmWriter::write(dir / "cancelled.otbm", gzMap, OtbmVersion::V2, &store,
                                    OtbmConversionMode::None, OtbmWriteTarget::Otbm, nullptr, cancelOpt);
  require(!cr.success && cr.error == "Cancelled", "is_cancelled must abort cleanly");
}

} // namespace OtbmParityTest
