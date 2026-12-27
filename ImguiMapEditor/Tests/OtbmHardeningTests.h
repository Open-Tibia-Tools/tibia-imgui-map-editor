#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/IZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/Spawns/ISpawnCodec.h"
#include "IO/Spawns/SpawnCodecRegistry.h"
#include "IO/Zones/IZoneCodec.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "OtbmParityRegressionHelpers.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace OtbmHardeningTests {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using OtbmParityTest::containsSubseq;
using OtbmParityTest::readBytes;
using OtbmParityTest::require;
using OtbmParityTest::writeFooter;
using OtbmParityTest::writeHeader;

// Mock flag-based IZoneStore + IZoneCodec using custom bit 0x0080 and counted u16[] framing
class MockFlagZoneStore final : public IZoneStore {
public:
  static constexpr std::string_view kSystemId = "mock_flag_zone";
  static constexpr uint32_t kFlagBit = 0x0080u;

  std::map<Position, std::vector<uint16_t>> tiles;

  void setZones(const Position &pos, std::vector<uint16_t> ids) {
    if (ids.empty()) {
      tiles.erase(pos);
    } else {
      tiles[pos] = std::move(ids);
    }
  }

  [[nodiscard]] std::vector<uint16_t> getZones(const Position &pos) const {
    const auto it = tiles.find(pos);
    return it != tiles.end() ? it->second : std::vector<uint16_t>{};
  }

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kSystemId;
  }
  [[nodiscard]] std::unique_ptr<IZoneStore> clone() const override {
    auto out = std::make_unique<MockFlagZoneStore>();
    out->tiles = tiles;
    return out;
  }
  void clear() override { tiles.clear(); }
  [[nodiscard]] bool empty() const noexcept override { return tiles.empty(); }
  [[nodiscard]] bool hasDataAt(const Position &p) const noexcept override {
    return tiles.contains(p);
  }
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload> extractClipboardPayload(
      std::span<const Position>, const Position &) const override {
    return nullptr;
  }
  bool applyClipboardPayload(const IZoneClipboardPayload &, const Position &,
                             bool) override {
    return false;
  }
  void clearPositions(std::span<const Position> positions) override {
    for (const auto &p : positions) {
      tiles.erase(p);
    }
  }
  void beginHistoryRecording() override {}
  void recordPositionsBefore(std::span<const Position>) override {}
  void recordMetadataBefore() override {}
  [[nodiscard]] std::unique_ptr<IZoneDelta> finishHistoryRecording() override {
    return nullptr;
  }
  void cancelHistoryRecording() override {}
  void collectOverlayPrimitives(
      int32_t, int32_t, int32_t, int32_t, int16_t,
      std::vector<ZoneOverlayPrimitive> &) const override {}
};

class MockFlagZoneCodec final : public IZoneCodec {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return MockFlagZoneStore::kSystemId;
  }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Mock Flag Zones";
  }
  [[nodiscard]] int priority() const noexcept override { return 50; }
  [[nodiscard]] std::unique_ptr<IZoneStore> createEmptyStore() const override {
    return std::make_unique<MockFlagZoneStore>();
  }
  [[nodiscard]] bool allowsDiskAutoProbe() const noexcept override {
    return false;
  }
  [[nodiscard]] bool allowsTileFlagBy(
      const EffectiveFormatRules &) const noexcept override {
    return true;
  }
  [[nodiscard]] ProbeConfidence probe(const ZoneProbeContext &,
                                      std::string * = nullptr) const override {
    return ProbeConfidence::None;
  }
  [[nodiscard]] uint32_t handledTileFlagMask() const noexcept override {
    return MockFlagZoneStore::kFlagBit;
  }
  [[nodiscard]] uint32_t tileFlagMaskFor(
      const Position &pos, const IZoneStore &store) const noexcept override {
    return store.hasDataAt(pos) ? MockFlagZoneStore::kFlagBit : 0u;
  }
  void writeOtbmTileFlagTrailingBytes(NodeFileWriteHandle &writer,
                                      const Position &pos,
                                      const IZoneStore &store) const override {
    const auto *ms = dynamic_cast<const MockFlagZoneStore *>(&store);
    if (!ms) return;
    const auto ids = ms->getZones(pos);
    if (ids.empty()) return;
    writer.writeU16(static_cast<uint16_t>(ids.size()));
    for (uint16_t id : ids) {
      writer.writeU16(id);
    }
  }
  [[nodiscard]] bool readOtbmTileFlagTrailingBytes(
      uint32_t tile_flags, std::span<const uint8_t> payload, size_t &offset,
      const Position &, std::vector<uint16_t> &out_zone_ids,
      std::vector<std::string> &) const override {
    if ((tile_flags & MockFlagZoneStore::kFlagBit) == 0u) return true;
    if (offset + 2u > payload.size()) return false;
    const uint16_t count = static_cast<uint16_t>(
        payload[offset] | (static_cast<uint16_t>(payload[offset + 1u]) << 8u));
    offset += 2u;
    if (offset + static_cast<size_t>(count) * 2u > payload.size()) return false;
    for (uint16_t i = 0; i < count; ++i) {
      const uint16_t id = static_cast<uint16_t>(
          payload[offset] | (static_cast<uint16_t>(payload[offset + 1u]) << 8u));
      offset += 2u;
      out_zone_ids.push_back(id);
    }
    return true;
  }
  void applyTileFlagZoneIds(const Position &pos,
                            std::span<const uint16_t> zone_ids,
                            IZoneStore &store) const override {
    if (auto *ms = dynamic_cast<MockFlagZoneStore *>(&store)) {
      ms->setZones(pos, std::vector<uint16_t>(zone_ids.begin(), zone_ids.end()));
    }
  }
};

class MockSplitSpawnCodec final : public ISpawnCodec {
public:
  static constexpr std::string_view kId = "mock_split_spawn";

  [[nodiscard]] std::string_view codecId() const noexcept override { return kId; }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Mock Split Spawn";
  }
  [[nodiscard]] SpawnStorageMode storageMode() const noexcept override {
    return SpawnStorageMode::SplitMonsterNpc;
  }
  [[nodiscard]] bool canReadRootTag(std::string_view) const noexcept override {
    return false;
  }
  [[nodiscard]] ParsedSpawnFile parseFile(const fs::path &,
                                          const SpawnReadOptions &) const override {
    return {};
  }
  [[nodiscard]] SpawnReadResult read(const fs::path &, ChunkedMap &,
                                     const SpawnReadOptions &) const override {
    return {};
  }
  [[nodiscard]] SpawnWriteResult write(const fs::path &path, const ChunkedMap &,
                                       const SpawnWriteOptions &opts) const override {
    SpawnWriteResult res;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << (opts.filter == SpawnKindFilter::NpcsOnly ? "<mock-npcs/>"
                                                     : "<mock-monsters/>");
    res.success = out.good();
    res.creatures_written = 1u;
    return res;
  }
};

inline void testIdConverterPromotesExtendedIdsOnCanaryV3AndV5(
    const fs::path &dir, const ItemDefinitionStore &store) {
  struct Case {
    const char *name;
    OtbmVersion ver;
    uint32_t major;
    uint32_t minor;
    bool write_ext_zone;
  };
  const Case cases[] = {
      {"canary_v3_items44", OtbmVersion::V3, 4u, 4u, false},
      {"canary_v3_extzone", OtbmVersion::V3, 3u, 57u, true},
      {"canary_v5_uncomp", OtbmVersion::V5, 4u, 4u, false},
  };
  for (const auto &c : cases) {
    const fs::path inP = dir / (std::string(c.name) + "_in.otbm");
    const fs::path outP = dir / (std::string(c.name) + "_out.otbm");
    {
      NodeFileWriteHandle w(inP, "OTBM");
      writeHeader(w, c.ver, c.major, c.minor);
      if (c.write_ext_zone) {
        w.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtZoneFile));
        w.writeString("world-zones.xml");
      }
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(10); w.writeU16(10); w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item));
      w.writeU16(300); // converts to client_id 70002 (> 65535)
      w.endNode();
      w.endNode();
      w.endNode();
      writeFooter(w);
    }
    const auto conv = OtbmIdConverter::convert(
        inP, outP, ConversionDirection::ServerToClient, &store);
    require(conv.success && conv.items_converted == 1u,
            std::string("OtbmIdConverter must promote >65535 on ") + c.name +
                ": " + conv.error);
    const auto bytes = readBytes(outP);
    require(containsSubseq(bytes, {'s', 'e', 'r', 'v', 'e', 'r', 'I', 'd'}),
            std::string("Converted ") + c.name + " must contain AttributeMap serverId");
    const auto rd = OtbmReader::read(outP, &store);
    require(rd.success && rd.map != nullptr &&
                rd.map->getTile(Position{10, 10, 7}) != nullptr &&
                rd.map->getTile(Position{10, 10, 7})->getItemCount() == 1u &&
                rd.map->getTile(Position{10, 10, 7})->getItem(0)->getServerId() == 70002u,
            std::string("Reloaded ") + c.name + " must preserve promoted serverId 70002");
  }

  // Plain TFS V3 (3.57, no Canary headers) must still reject > 65535 cleanly
  const fs::path tfsIn = dir / "tfs_v3_reject_ext.otbm";
  {
    NodeFileWriteHandle w(tfsIn, "OTBM");
    writeHeader(w, OtbmVersion::V3, 3u, 57u);
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(0); w.writeU8(0);
    w.startNode(static_cast<uint8_t>(OtbmNode::Item));
    w.writeU16(300);
    w.endNode(); w.endNode(); w.endNode();
    writeFooter(w);
  }
  const auto tfsConv = OtbmIdConverter::convert(
      tfsIn, dir / "tfs_v3_reject_ext_out.otbm",
      ConversionDirection::ServerToClient, &store);
  require(!tfsConv.success,
          "Plain TFS V3 must still reject > 65535 item ID promotion");
}

inline void testCustomFlagZoneCodecRoundTripAndIdConverter(
    const fs::path &dir, const ItemDefinitionStore &store) {
  auto codecs = ZoneCodecRegistry::createDefault();
  codecs.registerCodec(std::make_unique<MockFlagZoneCodec>());

  ChunkedMap map;
  map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "CustomFlag");
  MapFormatProfile prof = map.getFormatProfile();
  prof.zone_system_id = std::string(MockFlagZoneStore::kSystemId);
  map.setFormatProfile(prof);
  auto zs = std::make_unique<MockFlagZoneStore>();
  zs->setZones(Position{12, 14, 7}, {11u, 22u, 33u});
  map.setZoneStore(std::move(zs));
  auto *tile = map.getOrCreateTile(Position{12, 14, 7});
  tile->setGround(std::make_unique<Item>(100));
  tile->addItem(std::make_unique<Item>(200));

  const fs::path otbmPath = dir / "custom_flag_zone.otbm";
  OtbmWriteOptions wOpts;
  wOpts.zone_codecs = &codecs;
  const auto wRes = OtbmWriter::write(otbmPath, map, OtbmVersion::V3, &store,
                                      OtbmConversionMode::None,
                                      OtbmWriteTarget::Otbm, nullptr, wOpts);
  require(wRes.success, "Custom flag-zone write failed: " + wRes.error);

  OtbmReadOptions rOpts;
  rOpts.client_data = &store;
  rOpts.zone_codecs = &codecs;
  const auto rRes = OtbmReader::read(otbmPath, rOpts);
  require(rRes.success && rRes.map != nullptr &&
              rRes.map->getZoneStore() != nullptr &&
              rRes.map->getZoneStore()->systemId() == MockFlagZoneStore::kSystemId,
          "OtbmFastReader failed to hydrate custom flag-zone IZoneStore");
  const auto *loaded =
      dynamic_cast<const MockFlagZoneStore *>(rRes.map->getZoneStore());
  require(loaded != nullptr &&
              loaded->getZones(Position{12, 14, 7}) ==
                  (std::vector<uint16_t>{11u, 22u, 33u}),
          "Custom flag-zone IDs mismatch after OtbmWriter -> OtbmFastReader");

  // Also verify OtbmIdConverter forwards custom flag-codec trailing bytes cleanly
  const fs::path convPath = dir / "custom_flag_zone_conv.otbm";
  const auto conv = OtbmIdConverter::convert(
      otbmPath, convPath, ConversionDirection::ServerToClient, &store, &codecs);
  require(conv.success && conv.items_converted == 2u,
          "OtbmIdConverter failed on custom flag-zone tile: " + conv.error);
  const auto rConv = OtbmReader::read(convPath, rOpts);
  const auto *convStore =
      rConv.map ? dynamic_cast<const MockFlagZoneStore *>(rConv.map->getZoneStore())
                : nullptr;
  require(rConv.success && convStore != nullptr &&
              convStore->getZones(Position{12, 14, 7}) ==
                  (std::vector<uint16_t>{11u, 22u, 33u}),
          "OtbmIdConverter corrupted custom flag-zone trailing bytes");
}

inline void testCanaryDuplicateTileClearsOldZonesAndPositions(
    const fs::path &dir, const ItemDefinitionStore &store) {
  // 1) Same TileArea + Cross-TileArea (20 areas triggers multi-threaded batch merge!)
  const fs::path p = dir / "canary_dup_zones.otbm";
  {
    NodeFileWriteHandle w(p, "OTBM");
    writeHeader(w, OtbmVersion::V5, 4u, 4u);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtZoneFile));
    w.writeString("world-zones.xml");

    // Area 0:
    //  - (10,10,7) written twice in same TileArea: first with zone [5, 9], then ground-only (no zone)
    //  - (11,10,7) written twice in same TileArea: first with zone [7], then zone [42]
    //  - (12,10,7) written here with zone [13, 14], overwritten in Area 19 with ground-only
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    {
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
      w.writeU16(2); w.writeU16(5); w.writeU16(9);
      w.endNode();
      w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(1); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
      w.writeU16(1); w.writeU16(7);
      w.endNode();
      w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(1); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
      w.writeU16(1); w.writeU16(42);
      w.endNode();
      w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(2); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
      w.writeU16(2); w.writeU16(13); w.writeU16(14);
      w.endNode();
      w.endNode();
    }
    w.endNode();

    // Filler areas 1..18 so parallel worker pool (>= 16 TileAreas) executes
    for (int i = 1; i < 19; ++i) {
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(static_cast<uint16_t>(50 + i * 2));
      w.writeU16(50);
      w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.endNode();
      w.endNode();
    }

    // Area 19: overwrites (12,10,7) across workers with ground-only (NO TileZone)
    w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
    w.writeU16(10); w.writeU16(10); w.writeU8(7);
    w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
    w.writeU8(2); w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
    w.endNode();
    w.endNode();
    writeFooter(w);
  }

  const auto rd = OtbmReader::read(p, &store);
  require(rd.success && rd.map != nullptr && rd.map->getCanaryZoneStore() != nullptr,
          "Canary duplicate zone read failed");
  const auto *cz = rd.map->getCanaryZoneStore();
  require(!cz->hasDataAt(Position{10, 10, 7}),
          "Same-TileArea Canary duplicate overwrite must clear old canary_zone_tiles");
  require(cz->getZoneIds(Position{11, 10, 7}) == (std::vector<uint16_t>{42u}),
          "Same-TileArea Canary duplicate zone replace mismatch");
  require(!cz->hasDataAt(Position{12, 10, 7}),
          "Cross-TileArea Canary duplicate overwrite must clear old canary_zone_tiles & positions_with_zones");
}

inline void testAttributeMapStringDiagnosticsAndPreservedInt32Reset(
    const fs::path &dir, const ItemDefinitionStore &store) {
  // 1) AttributeMap key/value/desc diagnostics + non-suppression of server_limit after wire_u16
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "Diag");
    auto *t = map.getOrCreateTile(Position{5, 5, 7});
    t->setGround(std::make_unique<Item>(100));

    // Item 1: exceeds u16 wire limit (> 65535) in native text attribute
    auto huge_text = std::make_unique<Item>(200);
    huge_text->setType(store.getItemTypeByServerId(200));
    huge_text->setText(std::string(70000u, 'A'));
    t->addItem(std::move(huge_text));

    // Item 2: AttributeMap key with 0xFD, string value >= 8192 bytes, and desc >= 8192 + 0xFD
    auto am_item = std::make_unique<Item>(200);
    am_item->setType(store.getItemTypeByServerId(200));
    am_item->setGenericAttribute(std::string("bad\xFDkey"), std::string(8500u, 'B'));
    std::string bad_desc(8300u, 'C');
    bad_desc[10] = '\xFD';
    am_item->setDescription(std::move(bad_desc));
    t->addItem(std::move(am_item));

    const auto w = OtbmWriter::write(dir / "attrmap_str_diag.otbm", map,
                                     OtbmVersion::V5, &store);
    require(w.success, "AttributeMap string diagnostics write failed");
    require(w.diagnostics.oversized_strings >= 3u,
            "Wire u16 text overflow + AttributeMap >=8192 value & desc must increment oversized_strings");
    require(w.diagnostics.non_utf8_0xfd_strings >= 2u,
            "AttributeMap key & desc 0xFD bytes must increment non_utf8_0xfd_strings");
    bool saw_server_limit_warn = false;
    bool saw_u16_omit_warn = false;
    for (const auto &warn : w.warnings) {
      if (warn.find("8192") != std::string::npos) {
        saw_server_limit_warn = true;
      }
      if (warn.find("65535") != std::string::npos) {
        saw_u16_omit_warn = true;
      }
    }
    require(saw_u16_omit_warn && saw_server_limit_warn,
            "server_limit (>= 8192) warning must NOT be suppressed after an earlier wire_u16 omission");
  }

  // 2) resolvePreservedInt32 must NOT resurrect stale 70000 when action_id/tier reset to 0,
  //    while preserving exact multiples (65536 / 256) when typed field is 0!
  {
    Item it(200);
    it.setActionId(static_cast<uint16_t>(70000));
    it.setGenericAttribute("aid", int64_t{70000});
    it.setTier(static_cast<uint8_t>(300));
    it.setGenericAttribute("tier", int64_t{300});

    require(OtbmItemAttrCodec::resolvePreservedInt32(it, "aid", it.getActionId(), 0xFFFF) == 70000 &&
                OtbmItemAttrCodec::resolvePreservedInt32(it, "tier", it.getTier(), 0xFF) == 300,
            "Untouched overflowing aid=70000 / tier=300 must resolve to full int32");

    // User explicitly resets action_id & tier to 0
    it.setActionId(0u);
    it.setTier(0u);
    require(!OtbmItemAttrCodec::resolvePreservedInt32(it, "aid", it.getActionId(), 0xFFFF).has_value() &&
                !OtbmItemAttrCodec::resolvePreservedInt32(it, "tier", it.getTier(), 0xFF).has_value(),
            "Resetting action_id/tier to 0 must NOT resurrect stale 70000/300");

    // Round-trip save must drop stale aid=70000 when action_id == 0
    ChunkedMap m;
    m.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "ResetAid");
    auto *tile = m.getOrCreateTile(Position{4, 4, 7});
    tile->setGround(std::make_unique<Item>(100));
    tile->addItem(std::make_unique<Item>(it));
    const fs::path resetP = dir / "reset_aid.otbm";
    require(OtbmWriter::write(resetP, m, OtbmVersion::V5, &store).success,
            "Reset aid write failed");
    const auto rd = OtbmReader::read(resetP, &store);
    const Item *reloaded = rd.map->getTile(Position{4, 4, 7})->getItem(0);
    require(reloaded->getActionId() == 0u &&
                reloaded->getGenericAttribute("aid") == nullptr &&
                reloaded->getTier() == 0u &&
                reloaded->getGenericAttribute("tier") == nullptr,
            "Reloaded item must NOT resurrect stale aid=70000 or tier=300 after reset to 0");

    // Exact wraparound multiple (65536 & 0xFFFF == 0, 256 & 0xFF == 0) STILL preserved when typed==0
    Item mult(200);
    mult.setActionId(0u);
    mult.setGenericAttribute("aid", int64_t{65536});
    mult.setTier(0u);
    mult.setGenericAttribute("tier", int64_t{256});
    require(OtbmItemAttrCodec::resolvePreservedInt32(mult, "aid", mult.getActionId(), 0xFFFF) == 65536 &&
                OtbmItemAttrCodec::resolvePreservedInt32(mult, "tier", mult.getTier(), 0xFF) == 256,
            "Exact wraparound multiples (65536 / 256) must still preserve when typed == 0");
  }

  // 3) OtbmWriterItems clamps subtype > 255 to 255 instead of silent u8 wraparound
  {
    ChunkedMap m;
    m.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "SubClamp");
    auto *tile = m.getOrCreateTile(Position{6, 6, 7});
    tile->setGround(std::make_unique<Item>(100));
    auto stackable = std::make_unique<Item>(202);
    stackable->setType(store.getItemTypeByServerId(202));
    stackable->setSubtype(300u);
    tile->addItem(std::move(stackable));

    const fs::path clampP = dir / "subtype_clamp.otbm";
    const auto w = OtbmWriter::write(clampP, m, OtbmVersion::V3, &store);
    bool saw_clamp_warn = false;
    for (const auto &warn : w.warnings) {
      if (warn.find("255") != std::string::npos) {
        saw_clamp_warn = true;
      }
    }
    require(w.success && saw_clamp_warn,
            "Subtype > 255 must emit a clamp warning");
    const auto rd = OtbmReader::read(clampP, &store);
    require(rd.success && rd.map->getTile(Position{6, 6, 7})->getItem(0)->getSubtype() == 255u,
            "Clamped u8 subtype must round-trip as 255 (not truncated to 44)");
  }

  // 4) SpawnXmlWriter dispatches custom split codec via SpawnCodecRegistry
  {
    auto registry = SpawnCodecRegistry::createDefault();
    registry.registerCodec(std::make_unique<MockSplitSpawnCodec>());
    ChunkedMap m;
    m.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u);
    MapFormatProfile prof = m.getFormatProfile();
    prof.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    prof.spawn_codec_id = std::string(MockSplitSpawnCodec::kId);
    m.setFormatProfile(prof);

    const fs::path mp = dir / "custom_split-monster.xml";
    const fs::path np = dir / "custom_split-npc.xml";
    SpawnWriteOptions mOpts;
    mOpts.filter = SpawnKindFilter::MonstersOnly;
    SpawnWriteOptions nOpts;
    nOpts.filter = SpawnKindFilter::NpcsOnly;
    const auto mRes = SpawnXmlWriter::write(mp, m, mOpts, &registry);
    const auto nRes = SpawnXmlWriter::write(np, m, nOpts, &registry);
    require(mRes.success && nRes.success && fs::exists(mp) && fs::exists(np),
            "SpawnXmlWriter::write failed to dispatch custom split codec");
    require(containsSubseq(readBytes(mp), {'<', 'm', 'o', 'c', 'k', '-', 'm', 'o', 'n', 's', 't', 'e', 'r', 's'}) &&
                containsSubseq(readBytes(np), {'<', 'm', 'o', 'c', 'k', '-', 'n', 'p', 'c', 's'}),
            "SpawnXmlWriter::write bypassed profile.spawn_codec_id in split mode");
  }
}

inline void runAll(const fs::path &dir, const ItemDefinitionStore &store) {
  testIdConverterPromotesExtendedIdsOnCanaryV3AndV5(dir, store);
  testCustomFlagZoneCodecRoundTripAndIdConverter(dir, store);
  testCanaryDuplicateTileClearsOldZonesAndPositions(dir, store);
  testAttributeMapStringDiagnosticsAndPreservedInt32Reset(dir, store);
}

} // namespace OtbmHardeningTests
