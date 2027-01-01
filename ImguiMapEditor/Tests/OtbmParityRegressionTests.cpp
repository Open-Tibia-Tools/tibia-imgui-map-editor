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
#include "Tests/TestEntry.h"
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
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

void testUnknownAttr128PreservedAsOpaqueAndNotEmittedOnCanary(
    const fs::path &dir, const ItemDefinitionStore &store) {
  // Unexpected byte 128 in an OTBM item is treated as an unknown opaque attr with warning,
  // and Canary/Crystal writer NEVER emits byte 128.
  const fs::path rawP = dir / "unknown_attr_128.otbm";
  {
    NodeFileWriteHandle w(rawP, "OTBM");
    writeHeader(w, OtbmVersion::V5, 4u, 4u);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(200);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(4321);
    w.writeU8(128); w.writeU16(1); w.writeString("legacy"); w.writeU8(4); w.writeU8(1);
    w.endNode();
    w.endNode();
    w.endNode();
    writeFooter(w);
  }
  const auto r1 = OtbmReader::read(rawP, &store);
  require(r1.success && r1.map && !r1.warnings.empty(),
          "Unexpected attr 128 must load gracefully with warning");
  const Item *it = r1.map->getTile(Position{10, 10, 7})->getItem(0);
  require(it && it->getActionId() == 4321 && it->hasOpaqueAttributes() &&
              it->getOpaqueAttributes()[0].attributeId == 128u,
          "Attr 128 must be captured as unknown opaque attribute");

  const fs::path outP = dir / "unknown_attr_128_canary_out.otbm";
  const auto wRes = OtbmWriter::write(outP, *r1.map, OtbmVersion::V5, &store);
  require(wRes.success && wRes.diagnostics.omitted_incompatible_item_attrs >= 1u,
          "Canary save must omit unknown attr 128 cleanly");
  const auto outBytes = readBytes(outP);
  require(!containsSubseq(outBytes, {'l', 'e', 'g', 'a', 'c', 'y'}),
          "Canary save must never re-emit opaque attr 128 bytes");
}

void testSnapshotOpaqueRuneDurationAndRecursive(const fs::path &dir,
                                                const ItemDefinitionStore &store) {
  // TileSnapshot undo/redo preserving PodiumData + opaque_attributes + invalid_otbm_data + Tile::opaque_data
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
  require(ri->getPodiumData() != nullptr && ri->getPodiumData()->look_type == 130 &&
              ri->getOpaqueAttributes().size() == 1 &&
              ri->getOpaqueAttributes()[0].attributeId == 77,
          "Undo/redo lost podium/opaque item attrs");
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
  // 1. Tile-only attr loop + \0\0\0\0 magic preservation + item opaque attrs passthrough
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
    w.writeU16(200);
    w.writeU8(77); w.writeU8(0x01); w.writeU8(0x02); // unknown attr preserved verbatim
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
  require(containsSubseq(cBytes, {77, 0x01, 0x02}),
          "IdConverter must preserve trailing unknown item attributes");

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

TME_TEST_MAIN(OtbmParityRegressionTests) {
  try {
    TempDirGuard tmp("tme-otbm-parity-regression-tests");
    const ItemDefinitionStore store = makeParityStore();
    testUnknownAttr128PreservedAsOpaqueAndNotEmittedOnCanary(tmp.path, store);
    testSnapshotOpaqueRuneDurationAndRecursive(tmp.path, store);
    testIdConverterFixesAndStoreCollision(tmp.path, store);
    OtbmParityTest::testHouseXmlEscapingAndStats(tmp.path, store);
    OtbmParityTest::testWaypointsAndV5EmptyNode(tmp.path, store);
    OtbmParityTest::testUtf8SubdirMixedSpawnAndRollback(tmp.path, store);
    OtbmParityTest::testFramingHeaderMagicCancelAndGzip(tmp.path, store);
    OtbmParityTest::testW2AStructuralHeadersV5AndRootV1(tmp.path, store);
    OtbmParityTest::testW2AItemAttrMatrix(tmp.path, store);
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
