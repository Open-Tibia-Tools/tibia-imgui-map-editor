#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Tile.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "OtbmHardeningTests.h"
#include "OtbmParityRegressionHelpers.h"
#include "OtbmParitySidecarTests.h"
#include "OtbmWave2AParityTests.h"
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using OtbmParityTest::TempDirGuard;
using OtbmParityTest::appendDoubleBytes;
using OtbmParityTest::containsSubseq;
using OtbmParityTest::encodeStringAttr;
using OtbmParityTest::makeParityStore;
using OtbmParityTest::readBytes;
using OtbmParityTest::require;
using OtbmParityTest::writeFooter;
using OtbmParityTest::writeHeader;

void testAttributeMapWireTypesAndV4DualWrite(const fs::path &dir,
                                             const ItemDefinitionStore &store) {
  // Raw Redux/TFS wire bytes: BOOLEAN = 4 (1 byte), DOUBLE = 5 (8 bytes)
  const fs::path rawP = dir / "attrmap_wire.otbm";
  const double expectedDouble = 3.25;
  {
    NodeFileWriteHandle w(rawP, "OTBM");
    writeHeader(w, OtbmVersion::V4);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(200);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
    w.writeU16(2);
    w.writeString("flag"); w.writeU8(4); w.writeU8(1); // BOOLEAN = 4
    w.writeString("rate"); w.writeU8(5);              // DOUBLE = 5
    std::vector<uint8_t> dBytes;
    appendDoubleBytes(dBytes, expectedDouble);
    w.writeRAW(dBytes.data(), dBytes.size());
    w.endNode();
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const auto r1 = OtbmReader::read(rawP, &store);
  require(r1.success && r1.map, "attrmap_wire read failed");
  const Item *it = r1.map->getTile(Position{10, 10, 7})->getItem(0);
  const auto *bv = std::get_if<bool>(it->getGenericAttribute("flag"));
  const auto *dv = std::get_if<double>(it->getGenericAttribute("rate"));
  require(bv && *bv && dv && std::abs(*dv - expectedDouble) < 1e-12,
          "AttributeMap BOOLEAN=4 / DOUBLE=5 read failed");

  const fs::path outP = dir / "attrmap_wire_out.otbm";
  require(OtbmWriter::write(outP, *r1.map, OtbmVersion::V4, &store).success, "attrmap write failed");
  const auto outBytes = readBytes(outP);
  require(containsSubseq(outBytes, {'f', 'l', 'a', 'g', 4, 1}), "Writer must emit BOOLEAN = 4 (1 byte)");
  std::vector<uint8_t> rateSeq = {'r', 'a', 't', 'e', 5};
  appendDoubleBytes(rateSeq, expectedDouble);
  require(containsSubseq(outBytes, rateSeq), "Writer must emit DOUBLE = 5 (8 bytes)");

  // Canary V4 (use_attribute_map=true): AttributeMap dual write + overflowing tier=300 / aid=70000
  // + 2nd-save preservation (P1-08) + strip stale serverId + Canary podium AttributeMap (P0-05)
  ChunkedMap v4;
  v4.createNew(64, 64, 1340, static_cast<uint32_t>(OtbmVersion::V4), 3, 60);
  v4.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V4,
      .use_attribute_map = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
  });
  auto *t = v4.getOrCreateTile(Position{5, 5, 7});
  auto dual = std::make_unique<Item>(200);
  dual->setType(store.getItemTypeByServerId(200));
  dual->setActionId(static_cast<uint16_t>(70000));
  dual->setGenericAttribute("aid", static_cast<int64_t>(70000));
  dual->setUniqueId(555);
  dual->setText("Hi");
  dual->setDescription("Desc");
  dual->setCharges(42);
  dual->setTier(static_cast<uint8_t>(300));
  dual->setGenericAttribute("tier", static_cast<int64_t>(300));
  dual->setGenericAttribute("serverId", static_cast<int64_t>(99999)); // stale on <=0xFFFF item
  t->addItem(std::move(dual));

  auto pod = std::make_unique<Item>(203);
  pod->setType(store.getItemTypeByServerId(203));
  pod->setPodiumData(PodiumData{
      .direction = 2,
      .show_platform = true,
      .show_outfit = true,
      .show_mount = true,
      .look_type = 128,
      .look_head = 10,
      .look_body = 20,
      .look_legs = 30,
      .look_feet = 40,
      .look_addon = 3,
      .look_mount = 901,
      .mount_head = 1,
      .mount_body = 2,
      .mount_legs = 3,
      .mount_feet = 4,
  });
  t->addItem(std::move(pod));

  const fs::path dualP = dir / "v4_dual.otbm";
  require(OtbmWriter::write(dualP, v4, OtbmVersion::V4, &store).success, "V4 dual write failed");
  const auto dualBytes = readBytes(dualP);
  require(!containsSubseq(dualBytes, {128, 0, 0, 0xFF}), "Podium-only item must NOT emit empty AttributeMap (128,0,0,0xFF)");
  require(containsSubseq(dualBytes, {'P', 'o', 'd', 'i', 'u', 'm', 'V', 'i', 's', 'i', 'b', 'l', 'e'}),
          "Canary V4 podium must emit PodiumVisible in AttributeMap (128)");
  require(!containsSubseq(dualBytes, {'s', 'e', 'r', 'v', 'e', 'r', 'I', 'd'}),
          "Stale serverId must be stripped when effective server_id <= 0xFFFF");

  const auto dr = OtbmReader::read(dualP, &store);
  require(dr.success && dr.map, "V4 dual read failed");
  const Item *dIt = dr.map->getTile(Position{5, 5, 7})->getItem(0);
  require(dIt->getUniqueId() == 555 && dIt->getText() == "Hi" &&
              dIt->getDescription() == "Desc" && dIt->getCharges() == 42,
          "V4 dual native fields mismatch");
  const auto *aidBig = std::get_if<int64_t>(dIt->getGenericAttribute("aid"));
  const auto *tierBig = std::get_if<int64_t>(dIt->getGenericAttribute("tier"));
  require(aidBig && *aidBig == 70000 && tierBig && *tierBig == 300,
          "Overflowing aid=70000 / tier=300 must be preserved in AttributeMap");
  const Item *dPod = dr.map->getTile(Position{5, 5, 7})->getItem(1);
  require(dPod && dPod->getPodiumData() && dPod->getPodiumData()->look_type == 128 &&
              dPod->getPodiumData()->look_mount == 901,
          "V4 typed PodiumData round-trip mismatch");

  // P1-08: 2nd-save preservation of overflowing aid=70000 / tier=300 (when typed u16/u8 is 0)
  const fs::path dualP2 = dir / "v4_dual_second_save.otbm";
  require(OtbmWriter::write(dualP2, *dr.map, OtbmVersion::V4, &store).success,
          "V4 dual 2nd write failed");
  const auto dr2 = OtbmReader::read(dualP2, &store);
  require(dr2.success && dr2.map, "V4 dual 2nd read failed");
  const Item *dIt2 = dr2.map->getTile(Position{5, 5, 7})->getItem(0);
  const auto *aidBig2 = std::get_if<int64_t>(dIt2->getGenericAttribute("aid"));
  const auto *tierBig2 = std::get_if<int64_t>(dIt2->getGenericAttribute("tier"));
  require(aidBig2 && *aidBig2 == 70000 && tierBig2 && *tierBig2 == 300,
          "P1-08: 2nd save lost overflowing aid=70000 / tier=300");
}

void testSnapshotOpaqueRuneDurationAndRecursive(const fs::path &dir,
                                                const ItemDefinitionStore &store) {
  // TileSnapshot undo/redo preserving all generic_attributes types + PodiumData + opaque_attributes + invalid_otbm_data + Tile::opaque_data
  ChunkedMap map;
  map.createNew(64, 64, 1340, static_cast<uint32_t>(OtbmVersion::V4), 3, 60);
  const Position pos{15, 15, 7};
  HistoryManager hist;
  hist.beginOperation("Opaque snap", ActionType::Draw);
  hist.recordTileBefore(pos, map.getTile(pos));
  auto *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(9991);
  g->setInvalidOtbmData(InvalidOtbmItemData{InvalidOtbmItemKind::MissingGround, {0x07, 0x27}, std::nullopt});
  t->setGround(std::move(g));
  auto item = std::make_unique<Item>(200);
  item->setType(store.getItemTypeByServerId(200));
  item->setGenericAttribute("s", std::string("hello"));
  item->setGenericAttribute("i", static_cast<int64_t>(123456));
  item->setGenericAttribute("b", true);
  item->setGenericAttribute("d", 2.75);
  item->setPodiumData(PodiumData{.look_type = 130});
  item->addOpaqueAttribute(OpaqueTileAttribute{77, {0xAA, 0xBB}});
  t->addItem(std::move(item));
  auto oq = std::make_unique<InvalidZoneState>();
  oq->unknownMapFlags = (1u << 14);
  oq->rawMapFlags = (1u << 14) | 0x01u;
  oq->hasStructuralMismatch = true;
  OpaqueChildNode nested{20, {1, 2}, {OpaqueChildNode{21, {3, 4}, {}}}};
  oq->opaqueChildNodes.push_back(nested);
  t->setOpaqueData(std::move(oq));
  hist.endOperation(&map);

  require(!hist.undo(&map, &store).empty() && map.getTile(pos) == nullptr, "Snapshot undo failed");
  require(!hist.redo(&map, &store).empty(), "Snapshot redo failed");
  const Tile *rt = map.getTile(pos);
  require(rt && rt->getGround()->isInvalidOtbmItem() &&
              rt->getGround()->getInvalidOtbmData()->rawInlineBytes == (std::vector<uint8_t>{0x07, 0x27}),
          "Undo/redo lost ground invalid_otbm_data");
  const Item *ri = rt->getItem(0);
  require(*std::get_if<std::string>(ri->getGenericAttribute("s")) == "hello" &&
              *std::get_if<int64_t>(ri->getGenericAttribute("i")) == 123456 &&
              *std::get_if<bool>(ri->getGenericAttribute("b")) == true &&
              std::abs(*std::get_if<double>(ri->getGenericAttribute("d")) - 2.75) < 1e-12 &&
              ri->getPodiumData() != nullptr && ri->getPodiumData()->look_type == 130 &&
              ri->getOpaqueAttributes().size() == 1 &&
              ri->getOpaqueAttributes()[0].attributeId == 77,
          "Undo/redo lost generic/podium/opaque item attrs");
  const auto *roq = rt->getOpaqueData();
  require(roq && roq->unknownMapFlags == (1u << 14) && roq->rawMapFlags == ((1u << 14) | 0x01u) &&
              roq->hasStructuralMismatch && roq->opaqueChildNodes.size() == 1 &&
              roq->opaqueChildNodes[0].children.size() == 1 &&
              roq->opaqueChildNodes[0].children[0].nodeType == 21,
          "Undo/redo lost Tile::opaque_data");

  // RuneCharges (12) on non-stackable item + Duration (16..21) before ActionId (4) + recursive node 20 & malformed TileZone (19)
  const fs::path p = dir / "attrs_and_opaque.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeHeader(w, OtbmVersion::V2, 2, 5); // pre-8.20 so RuneCharges writes natively
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(30); w.writeU16(30); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(201);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::RuneCharges)); w.writeU8(17);
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(200);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Duration)); w.writeU32(500);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::DecayingState)); w.writeU8(2);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::WrittenDate)); w.writeU32(1000);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::WrittenBy)); w.writeString("Bob");
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::SleeperGuid)); w.writeU32(7);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::SleepStart)); w.writeU32(8);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(4321);
    w.endNode();
    w.startNode(20); w.writeU8(0x11);
    w.startNode(22); w.writeU8(0x22); w.endNode();
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
    w.writeU16(2); w.writeU16(9); // malformed
    w.startNode(23); w.writeU8(0x33); w.endNode();
    w.endNode();
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const auto rr1 = OtbmReader::read(p, &store);
  require(rr1.success && rr1.map, "attrs_and_opaque read failed");
  const fs::path rtP = dir / "attrs_and_opaque_rt.otbm";
  require(OtbmWriter::write(rtP, *rr1.map, OtbmVersion::V2, &store).success, "attrs_and_opaque write failed");
  const auto rr2 = OtbmReader::read(rtP, &store);
  require(rr2.success && rr2.map, "attrs_and_opaque re-read failed");
  const Tile *t2 = rr2.map->getTile(Position{30, 30, 7});
  require(t2 && t2->getItem(0)->getCharges() == 17, "RuneCharges on non-stackable item lost");
  require(t2->getItem(1)->getActionId() == 4321 &&
              t2->getItem(1)->getDuration() == 500u &&
              t2->getItem(1)->getOpaqueAttributes().size() == 5,
          "Duration..SleepStart before ActionId lost attributes on round-trip");
  const auto *o2 = t2->getOpaqueData();
  require(o2 && o2->opaqueChildNodes.size() == 1 &&
              o2->opaqueChildNodes[0].nodeType == 20 && o2->opaqueChildNodes[0].children.size() == 1 &&
              !rr1.warnings.empty(),
          "P1-12: Recursive OpaqueChildNode 20 must survive while malformed TileZone (19) is dropped");
}

void testIdConverterFixesAndStoreCollision(const fs::path &dir,
                                           const ItemDefinitionStore &store) {
  // 1. Redux BOOLEAN=4 in AttributeMap + 2. unknown attr before serverId + 5. tile-only attr loop + magic preservation
  const fs::path inV4 = dir / "conv_v4_fixes.otbm";
  {
    NodeFileWriteHandle w(inV4, std::string(4, '\0'));
    writeHeader(w, OtbmVersion::V4);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.writeU8(6); w.writeU8(0xAA); // unknown tile attr byte matching OtbmAttribute::Text (6)
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(300); // converts to 70002 (>65535)
    w.writeU8(77); w.writeU8(0x01); w.writeU8(0x02); // unknown attr before AttributeMap promotion
    w.endNode();
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(200);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap)); w.writeU16(1);
    w.writeString("ok"); w.writeU8(4); w.writeU8(1); // BOOLEAN = 4
    w.endNode();
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const fs::path outV4 = dir / "conv_v4_out.otbm";
  const auto cRes = OtbmIdConverter::convert(inV4, outV4, ConversionDirection::ServerToClient, &store);
  require(cRes.success, "IdConverter V4 fixes failed: " + cRes.error);
  const auto cBytes = readBytes(outV4);
  require(std::string(cBytes.begin(), cBytes.begin() + 4) == std::string(4, '\0'),
          "IdConverter must preserve \\0\\0\\0\\0 magic header");
  // Unknown attr 77 must stay AFTER promoted AttributeMap (never AttributeMap appended after 77)
  require(!containsSubseq(cBytes, {77, 0x01, 0x02, 128}),
          "IdConverter must NOT append AttributeMap after unknown item attr");
  require(containsSubseq(cBytes, {'o', 'k', 4, 1}), "IdConverter must preserve BOOLEAN=4");

  // 3. V1 inline OTBM_ATTR_ITEM count preserved
  const fs::path inV1 = dir / "conv_v1.otbm";
  {
    NodeFileWriteHandle w(inV1, "OTBM");
    writeHeader(w, OtbmVersion::V1);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(1); w.writeU16(1); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(202); w.writeU8(5);
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const fs::path outV1 = dir / "conv_v1_out.otbm";
  const auto cV1 = OtbmIdConverter::convert(inV1, outV1, ConversionDirection::ServerToClient, &store);
  require(cV1.success, "IdConverter V1 failed: " + cV1.error);
  require(containsSubseq(readBytes(outV1), {0x09, 0xD2, 0x07, 0x05}), // 2002 = 0x07D2, count = 5
          "IdConverter must preserve V1 inline OTBM_ATTR_ITEM count");

  // 4. Non-V4 > 0xFFFF rejected cleanly
  const fs::path inV2Ext = dir / "conv_v2_ext.otbm";
  {
    NodeFileWriteHandle w(inV2Ext, "OTBM");
    writeHeader(w, OtbmVersion::V2);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(1); w.writeU16(1); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(300); w.endNode(); // -> 70002
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const auto cFail = OtbmIdConverter::convert(inV2Ext, dir / "conv_v2_fail.otbm",
                                              ConversionDirection::ServerToClient, &store);
  require(!cFail.success, "IdConverter must reject > 0xFFFF on non-V4");

  // ItemDefinitionStore::rebuildIndexes() first-writer-wins on client_id collision
  ItemDefinitionStore colStore;
  ItemType a, b;
  a.server_id = 100; a.client_id = 5000;
  b.server_id = 1000; b.client_id = 5000;
  colStore.setItems({a, b});
  const ItemType *hit = colStore.getItemTypeByClientId(5000);
  require(hit && hit->server_id == 100,
          "ItemDefinitionStore::rebuildIndexes must use first-writer-wins on client_id collision");
}

} // namespace

int main() {
  try {
    TempDirGuard tmp("tme-otbm-parity-regression-tests");
    const ItemDefinitionStore store = makeParityStore();
    testAttributeMapWireTypesAndV4DualWrite(tmp.path, store);
    testSnapshotOpaqueRuneDurationAndRecursive(tmp.path, store);
    testIdConverterFixesAndStoreCollision(tmp.path, store);
    OtbmParityTest::testHouseXmlEscapingAndStats(tmp.path, store);
    OtbmParityTest::testWaypointsAndV5EmptyNode(tmp.path, store);
    OtbmParityTest::testUtf8SubdirMixedSpawnAndRollback(tmp.path, store);
    OtbmParityTest::testFramingHeaderMagicCancelAndGzip(tmp.path, store);
    OtbmParityTest::testW2AStructuralHeadersV6AndRootV1(tmp.path, store);
    OtbmParityTest::testW2AItemAttrMatrixAndCanaryPodium(tmp.path, store);
    OtbmParityTest::testW2ATileLayoutZonesAndSidecars(tmp.path, store);
    OtbmParityTest::testW2AEdgeCasesFluidsWaypointsTownsCustomAndConverter(tmp.path);
    OtbmHardeningTests::runAll(tmp.path, store);
    std::cout << "OtbmParityRegressionTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmParityRegressionTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
