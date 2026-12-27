#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Zones/CanaryZoneCodec.h"
#include "IO/Zones/TfsZoneCodec.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "OtbmParityRegressionHelpers.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace OtbmParityTest {

using namespace MapEditor::Domain;
using namespace MapEditor::IO;

inline void testW2AStructuralHeadersV6AndRootV1(const fs::path &dir,
                                                 const ItemDefinitionStore &store) {
  // P0-01: Empty OTBM_WAYPOINTS (15) emitted on V3, V4, V5, V6
  // P0-02: Fallback empty OTBM_ATTR_DESCRIPTION (01 00 00) when 0 MapData attrs written
  // P0-04: raw_version = 5 (OtbmVersion::V6) preserved across write/readHeader/read/IdConverter
  // P1-07: OtbmFastReader::read() populates map.getVersion() directly
  for (OtbmVersion ver : {OtbmVersion::V3, OtbmVersion::V4, OtbmVersion::V5, OtbmVersion::V6}) {
    ChunkedMap emptyMap;
    emptyMap.createNew(64, 64, 1525, toRawOtbmVersion(ver), 4, 4);
    auto emptyProf = emptyMap.getFormatProfile();
    emptyProf.zone_system_id.clear(); // Explicitly empty MapData (no ExtZoneFile)
    emptyMap.setFormatProfile(emptyProf);
    const fs::path p = dir / ("w2a_struct_v" + std::to_string(toRawOtbmVersion(ver)) + ".otbm");
    const auto w = OtbmWriter::write(p, emptyMap, ver, &store);
    require(w.success, "Struct write failed for ver=" + std::to_string(toRawOtbmVersion(ver)));
    require(w.diagnostics.emitted_empty_waypoints == 1u,
            "P0-01: V3+ must record emitted_empty_waypoints == 1");
    require(w.diagnostics.emitted_fallback_description == 1u,
            "P0-02: Empty MapData must record emitted_fallback_description == 1");
    const auto raw = readBytes(p);
    require(containsSubseq(raw, {0xFE, 0x0F, 0xFF}),
            "P0-01: V3+ must emit empty OTBM_WAYPOINTS node");
    require(containsSubseq(raw, {0xFE, 0x02, 0x01, 0x00, 0x00}),
            "P0-02: Empty MapData must emit fallback empty Description (01 00 00)");

    const auto hdr = OtbmReader::readHeader(p);
    require(hdr.success && hdr.version.raw_version == toRawOtbmVersion(ver) &&
                hdr.version.descriptions.empty(),
            "P0-04/P2-16: Header must preserve raw_version and drop empty fallback description");
    const auto rd = OtbmReader::read(p, &store);
    require(rd.success && rd.map != nullptr, "Struct read failed");
    require(rd.map->getDescriptions().empty(),
            "P2-16: Full read must drop empty fallback description consistently");
    require(rd.map->getVersion().items_major_version == 4u &&
                rd.map->getVersion().items_minor_version == 4u &&
                rd.map->getVersion().otbm_version == toRawOtbmVersion(ver),
            "P1-07: OtbmFastReader::read() must populate map.getVersion() directly");
  }

  // P0-04: OtbmIdConverter preserves raw_version = 5 (OtbmVersion::V6)
  {
    ChunkedMap v6;
    v6.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V6), 4, 4, "V6 Map");
    auto *t = v6.getOrCreateTile(Position{5, 5, 7});
    t->setGround(std::make_unique<Item>(100));
    t->addItem(std::make_unique<Item>(200));
    const fs::path inP = dir / "w2a_v6_in.otbm";
    const fs::path outP = dir / "w2a_v6_conv.otbm";
    require(OtbmWriter::write(inP, v6, OtbmVersion::V6, &store).success, "V6 write failed");
    const auto conv = OtbmIdConverter::convert(inP, outP, ConversionDirection::ServerToClient, &store);
    require(conv.success && conv.items_converted == 2u, "V6 IdConverter failed: " + conv.error);
    const auto hdr = OtbmReader::readHeader(outP);
    require(hdr.success && hdr.version.raw_version == 5u &&
                hdr.version.otbm_version == 5u,
            "P0-04: OtbmIdConverter must preserve raw_version=5 (V6)");
  }

  // P2-13: Accept OTBM_ROOTV1 (root_type == 1) in readHeader, read, and IdConverter
  {
    const fs::path rootV1P = dir / "w2a_rootv1.otbm";
    {
      NodeFileWriteHandle w(rootV1P, "OTBM");
      w.startNode(static_cast<uint8_t>(OtbmNode::RootV1));
      w.writeU32(static_cast<uint32_t>(OtbmVersion::V2));
      w.writeU16(64); w.writeU16(64); w.writeU32(3); w.writeU32(57);
      w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Description)); w.writeString("RootV1");
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(10); w.writeU16(10); w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.endNode(); w.endNode();
      writeFooter(w);
    }
    const auto hdr = OtbmReader::readHeader(rootV1P);
    require(hdr.success && hdr.version.description == "RootV1",
            "P2-13: readHeader must accept OTBM_ROOTV1 (1)");
    const auto rd = OtbmReader::read(rootV1P, &store);
    require(rd.success && rd.map && rd.map->getTile(Position{10, 10, 7}) != nullptr,
            "P2-13: read must accept OTBM_ROOTV1 (1)");
    const auto conv = OtbmIdConverter::convert(
        rootV1P, dir / "w2a_rootv1_conv.otbm", ConversionDirection::ServerToClient, &store);
    require(conv.success && conv.items_converted == 1u,
            "P2-13: IdConverter must accept OTBM_ROOTV1 (1)");
  }

  // P2-16: Missing MapData node must fail consistently in readHeader and read
  {
    const fs::path noMdP = dir / "w2a_no_mapdata.otbm";
    {
      NodeFileWriteHandle w(noMdP, "OTBM");
      w.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
      w.writeU32(static_cast<uint32_t>(OtbmVersion::V2));
      w.writeU16(64); w.writeU16(64); w.writeU32(3); w.writeU32(57);
      w.endNode(); w.close();
    }
    require(!OtbmReader::readHeader(noMdP).success && !OtbmReader::read(noMdP, &store).success,
            "P2-16: Missing MapData must fail in both readHeader and read");
  }
}

inline void testW2AItemAttrMatrixAndCanaryPodium(const fs::path &dir,
                                                 const ItemDefinitionStore &store) {
  auto makeRichMap = [&](const MapFormatProfile &profile, uint32_t maj, uint32_t min) {
    ChunkedMap m;
    m.createNew(64, 64, 1525, toRawOtbmVersion(profile.otbm_version), maj, min, "Matrix");
    m.setFormatProfile(profile);
    auto *t = m.getOrCreateTile(Position{10, 10, 7});
    t->setGround(std::make_unique<Item>(100));

    auto it = std::make_unique<Item>(203);
    it->setType(store.getItemTypeByServerId(203));
    it->setActionId(1111);
    it->setUniqueId(2222);
    it->setText("Hello");
    it->setDescription("Fancy desc");
    it->setCharges(500);
    it->setDuration(90000u);
    it->setTier(4);
    it->setPodiumData(PodiumData{
        .direction = 3,
        .show_platform = true,
        .show_outfit = true,
        .show_mount = true,
        .look_type = 136,
        .look_type_ex = 2160,
        .look_head = 11,
        .look_body = 22,
        .look_legs = 33,
        .look_feet = 44,
        .look_addon = 2,
        .look_mount = 850,
        .mount_head = 5,
        .mount_body = 6,
        .mount_legs = 7,
        .mount_feet = 8,
    });
    it->setGenericAttribute("boss_key", std::string("val"));
    it->addOpaqueAttribute(OpaqueTileAttribute{static_cast<uint8_t>(OtbmAttribute::DecayingState), {2}});
    it->addOpaqueAttribute(OpaqueTileAttribute{77, {0xAA, 0xBB}});
    t->addItem(std::move(it));

    auto ext = std::make_unique<Item>(70000);
    ext->setType(store.getItemTypeByServerId(70000));
    t->addItem(std::move(ext));
    return m;
  };

  // 1. Canary full (use_attribute_map=true) on V3, V5, V6 (P0-03, P0-04, P0-05)
  for (OtbmVersion ver : {OtbmVersion::V3, OtbmVersion::V5, OtbmVersion::V6}) {
    const MapFormatProfile prof{
        .server_family = ServerFamily::Canary,
        .otbm_version = ver,
        .use_attribute_map = true,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
    };
    auto m = makeRichMap(prof, 4, 4);
    const fs::path p = dir / ("w2a_canary_full_v" + std::to_string(toRawOtbmVersion(ver)) + ".otbm");
    const auto w = OtbmWriter::write(p, m, ver, &store);
    require(w.success && w.diagnostics.omitted_incompatible_item_attrs >= 3u,
            "P0-03: Canary full must omit Duration + DecayingState + unknown opaque with diagnostics");
    const auto bytes = readBytes(p);
    require(containsSubseq(bytes, {'L', 'o', 'o', 'k', 'T', 'y', 'p', 'e', 'E', 'x'}) &&
                containsSubseq(bytes, {'b', 'o', 's', 's', '_', 'k', 'e', 'y'}),
            "P0-04/P0-05: Canary AttributeMap must be emitted across V3/V5/V6");

    const auto r = OtbmReader::read(p, &store);
    require(r.success && r.map, "Canary full read failed");
    const Item *li = r.map->getTile(Position{10, 10, 7})->getItem(0);
    require(li->getActionId() == 1111 && li->getUniqueId() == 2222 &&
                li->getText() == "Hello" && li->getDescription() == "Fancy desc" &&
                li->getCharges() == 500 && li->getTier() == 4 &&
                li->getDuration() == 0u && !li->hasOpaqueAttributes(),
            "P0-03: Canary full round-trip attribute contract mismatch");
    require(li->getPodiumData() != nullptr &&
                li->getPodiumData()->direction == 3 &&
                li->getPodiumData()->look_type == 136 &&
                li->getPodiumData()->look_type_ex == 2160 &&
                li->getPodiumData()->look_mount == 850 &&
                li->getPodiumData()->mount_feet == 8 &&
                !li->hasGenericAttribute("LookType") &&
                !li->hasGenericAttribute("PodiumVisible"),
            "P0-05: Canary podium AttributeMap projection round-trip mismatch");
    require(r.map->getTile(Position{10, 10, 7})->getItem(1)->getServerId() == 70000u,
            "P0-04: Canary serverId > 65535 must round-trip across V3/V5/V6");
  }

  // P0-05: Missing LookDirection in Canary AttributeMap defaults to 2 (South)
  {
    const fs::path podDefP = dir / "w2a_canary_pod_default_dir.otbm";
    {
      NodeFileWriteHandle w(podDefP, "OTBM");
      writeHeader(w, OtbmVersion::V5, 4, 4);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(1); w.writeU16(1); w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile)); w.writeU8(0); w.writeU8(0);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(203);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap)); w.writeU16(2);
      w.writeString("PodiumVisible"); w.writeU8(2); w.writeU32(1);
      w.writeString("LookType"); w.writeU8(2); w.writeU32(128);
      w.endNode(); w.endNode(); w.endNode();
      writeFooter(w);
    }
    const auto r = OtbmReader::read(podDefP, &store);
    require(r.success && r.map, "Canary default dir read failed");
    const Item *pi = r.map->getTile(Position{1, 1, 7})->getItem(0);
    require(pi->getPodiumData() != nullptr && pi->getPodiumData()->direction == 2u &&
                pi->getPodiumData()->look_type == 128u && pi->getPodiumData()->show_outfit,
            "P0-05: Missing LookDirection must default to 2 (South)");
  }

  // 2. Canary strict / Crystal (use_attribute_map=false) (P0-03)
  {
    const MapFormatProfile prof{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V5,
        .use_attribute_map = false,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
    };
    auto m = makeRichMap(prof, 4, 4);
    const fs::path p = dir / "w2a_canary_strict.otbm";
    const auto w = OtbmWriter::write(p, m, OtbmVersion::V5, &store);
    require(w.success && w.diagnostics.omitted_incompatible_item_attrs >= 5u,
            "P0-03: Canary strict must omit Duration/Opaque/Podium/Tier/AttributeMap");
    const auto r = OtbmReader::read(p, &store);
    require(r.success && r.map, "Canary strict read failed");
    const Item *li = r.map->getTile(Position{10, 10, 7})->getItem(0);
    require(li->getDescription() == "Fancy desc" && li->getCharges() == 500 &&
                li->getDuration() == 0u && li->getTier() == 0u &&
                li->getPodiumData() == nullptr && !li->hasOpaqueAttributes() &&
                li->getGenericAttributes().empty(),
            "P0-03: Canary strict 9-attr contract mismatch");
  }

  // 3. TFS pre-10.97 (client 860, items 3.20) vs TFS 10.98+ (items 3.60) (P0-03)
  {
    const MapFormatProfile prof{.server_family = ServerFamily::Tfs, .otbm_version = OtbmVersion::V3};
    auto mOld = makeRichMap(prof, 3, 20);
    ClientVersion cv860(1, 860, "8.60", 20);
    cv860.setOtbMajor(3);
    OtbmWriteOptions oldOpts;
    oldOpts.rules = resolveFormatRules(prof, &cv860, 3, 20);
    const fs::path pOld = dir / "w2a_tfs_860.otbm";
    const auto wOld = OtbmWriter::write(pOld, mOld, OtbmVersion::V3, &store,
                                        OtbmConversionMode::None, OtbmWriteTarget::Otbm,
                                        nullptr, oldOpts);
    require(wOld.success && wOld.diagnostics.omitted_incompatible_item_attrs >= 2u,
            "P0-03: TFS 8.60 must omit Podium(40), Tier(41), and AttributeMap(128)");
    const auto rOld = OtbmReader::read(pOld, &store);
    const Item *liOld = rOld.map->getTile(Position{10, 10, 7})->getItem(0);
    require(liOld->getDuration() == 90000u && liOld->getOpaqueAttributes().size() == 2u &&
                liOld->getPodiumData() == nullptr && liOld->getTier() == 0u &&
                liOld->getGenericAttributes().empty(),
            "P0-03: TFS 8.60 native attrs mismatch");

    auto mNew = makeRichMap(prof, 3, 60);
    const fs::path pNew = dir / "w2a_tfs_1098.otbm";
    const auto wNew = OtbmWriter::write(pNew, mNew, OtbmVersion::V3, &store);
    require(wNew.success, "TFS 10.98 write failed");
    const auto rNew = OtbmReader::read(pNew, &store);
    const Item *liNew = rNew.map->getTile(Position{10, 10, 7})->getItem(0);
    require(liNew->getDuration() == 90000u && liNew->getTier() == 4u &&
                liNew->getPodiumData() != nullptr && liNew->getPodiumData()->look_type == 136u &&
                liNew->getOpaqueAttributes().size() == 2u &&
                liNew->getGenericAttributes().empty(),
            "P0-03: TFS 10.98+ must preserve Duration/Podium40/Tier41/Opaque and omit AttributeMap128");
  }
}

inline void testW2ATileLayoutZonesAndSidecars(const fs::path &dir,
                                              const ItemDefinitionStore &store) {
  // P0-06 (TFS): opaqueAttributes MUST be written strictly AFTER OTBM_ATTR_ITEM (9)
  {
    ChunkedMap m;
    m.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "TileOrder");
    auto *t = m.getOrCreateTile(Position{8, 8, 7});
    auto g = std::make_unique<Item>(100);
    g->setType(store.getItemTypeByServerId(100));
    t->setGround(std::move(g));
    auto oq = std::make_unique<InvalidZoneState>();
    oq->opaqueAttributes.push_back(OpaqueTileAttribute{77, {0xDE, 0xAD}});
    t->setOpaqueData(std::move(oq));

    const fs::path p = dir / "w2a_tile_order_tfs.otbm";
    require(OtbmWriter::write(p, m, OtbmVersion::V3, &store).success, "TFS tile order write failed");
    const auto bytes = readBytes(p);
    // Expect 0x09 (ITEM) 0x64 0x00 (id=100) followed immediately by 77 0xDE 0xAD
    require(containsSubseq(bytes, {0x09, 0x64, 0x00, 77, 0xDE, 0xAD}),
            "P0-06: TFS must write opaqueAttributes strictly AFTER OTBM_ATTR_ITEM");
    const auto r = OtbmReader::read(p, &store);
    require(r.success && r.map && r.map->getTile(Position{8, 8, 7})->hasGround() &&
                r.map->getTile(Position{8, 8, 7})->getGround()->getServerId() == 100u &&
                r.map->getTile(Position{8, 8, 7})->getOpaqueData()->opaqueAttributes.size() == 1u,
            "P0-06: TFS round-trip must preserve both ground and trailing opaqueAttributes");
  }

  // P0-06 & P2-06 (Canary SinglePassStrict): max 1 OTBM_ATTR_ITEM, convert extra rawInlineBytes to child,
  // drop opaqueAttributes & unknownMapFlags; P2-08 skip spawn-only tiles
  {
    ChunkedMap m;
    m.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4, "CanaryStrictTile");
    auto *t = m.getOrCreateTile(Position{9, 9, 7});
    auto g = std::make_unique<Item>(100);
    g->setType(store.getItemTypeByServerId(100));
    t->setGround(std::move(g));
    auto extraInline = std::make_unique<Item>(9992);
    extraInline->setInvalidOtbmData(InvalidOtbmItemData{
        InvalidOtbmItemKind::MissingItem, {0x08, 0x27}, std::nullopt});
    t->addItemDirect(std::move(extraInline));
    auto oq = std::make_unique<InvalidZoneState>();
    oq->opaqueAttributes.push_back(OpaqueTileAttribute{77, {0xEE}});
    oq->unknownMapFlags = (1u << 14);
    t->setOpaqueData(std::move(oq));

    // P2-08: Spawn-only tile at (12, 12, 7) must not be emitted into OTBM
    auto *spOnly = m.getOrCreateTile(Position{12, 12, 7});
    spOnly->setSpawn(std::make_unique<Spawn>(Position{12, 12, 7}, 3));
    spOnly->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));

    const fs::path p = dir / "w2a_tile_strict_canary.otbm";
    const auto w = OtbmWriter::write(p, m, OtbmVersion::V5, &store);
    require(w.success && w.tiles_written == 1u &&
                w.diagnostics.converted_extra_inline_items == 1u &&
                w.diagnostics.dropped_tile_opaque_attrs == 1u &&
                w.diagnostics.dropped_tile_unknown_flags == 1u &&
                w.diagnostics.skipped_spawn_only_tiles == 1u,
            "P0-06/P2-06/P2-08: Canary strict tile diagnostics mismatch");
    const auto r = OtbmReader::read(p, &store);
    require(r.success && r.map && r.map->getTile(Position{12, 12, 7}) == nullptr,
            "P2-08: Spawn-only tile must not exist in saved OTBM");
    const Tile *lt = r.map->getTile(Position{9, 9, 7});
    require(lt && lt->hasGround() && lt->getGround()->getServerId() == 100u &&
                lt->getItemCount() == 1u && lt->getItem(0)->getServerId() == 9992u &&
                (!lt->getOpaqueData() ||
                 (lt->getOpaqueData()->opaqueAttributes.empty() &&
                  lt->getOpaqueData()->unknownMapFlags == 0u)),
            "P0-06: Canary SinglePassStrict round-trip mismatch");
  }

  // Symmetric TfsZoneCodec (0x0040) round-trip + Canary rejection
  {
    ChunkedMap tfsZ;
    tfsZ.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "TfsZones");
    tfsZ.setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Tfs,
        .otbm_version = OtbmVersion::V3,
        .zone_system_id = std::string(ZoneSystems::kTfs),
    });
    auto tfsStore = std::make_unique<TfsZoneStore>();
    tfsStore->addZoneId(Position{4, 4, 7}, 3);
    tfsStore->addZoneId(Position{4, 4, 7}, 17);
    tfsZ.setZoneStore(std::move(tfsStore));
    auto *t = tfsZ.getOrCreateTile(Position{4, 4, 7});
    t->setGround(std::make_unique<Item>(100));

    const fs::path pTfs = dir / "w2a_tfs_zones.otbm";
    require(OtbmWriter::write(pTfs, tfsZ, OtbmVersion::V3, &store).success, "TFS zone write failed");
    const auto rTfs = OtbmReader::read(pTfs, &store);
    require(rTfs.success && rTfs.saw_tfs_tile_zones && rTfs.map->getTfsZoneStore() &&
                rTfs.map->getTfsZoneStore()->getZoneIds(Position{4, 4, 7}) ==
                    (std::vector<uint16_t>{3, 17}),
            "Symmetric TfsZoneCodec 0x0040 read/write round-trip failed");

    // Writing TFS zones under Canary rules must omit 0x0040 with diagnostic
    OtbmWriteOptions cOpts;
    cOpts.rules = resolveFormatRules(MapFormatProfile{.server_family = ServerFamily::Canary});
    const auto wDrop = OtbmWriter::write(dir / "w2a_tfs_zones_on_canary.otbm", tfsZ,
                                         OtbmVersion::V5, &store, OtbmConversionMode::None,
                                         OtbmWriteTarget::Otbm, nullptr, cOpts);
    require(wDrop.success && wDrop.diagnostics.omitted_disallowed_zone_tiles == 1u &&
                !wDrop.warnings.empty(),
            "Writing TFS 0x0040 zones under Canary rules must omit them with diagnostic");
  }

  // P0-08 & P1-10: stray zone_file omitted without active codec; TFS blocks attrs 23 & 24;
  // logical_output_path prevents .tmp.<pid>-zones.xml; sidecar overrides; drop -zone.xml fallback
  {
    ChunkedMap stray;
    stray.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "Stray");
    stray.setZoneFile("stray-zones.xml");
    const fs::path strayP = dir / "w2a_stray_zone.otbm";
    require(OtbmWriter::write(strayP, stray, OtbmVersion::V3, &store).success, "Stray write failed");
    const auto strayH = OtbmReader::readHeader(strayP);
    require(strayH.success && !strayH.version.has_ext_zone_file && strayH.zone_file.empty(),
            "P0-08: Must NOT emit ExtZoneFile (24) without active zone codec");

    // Staged .tmp. write with logical_output_path & sidecar overrides
    ChunkedMap staged;
    staged.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4, "Staged");
    {
      auto prof = staged.getFormatProfile();
      prof.zone_system_id = std::string(ZoneSystems::kCanary);
      staged.setFormatProfile(prof);
    }
    staged.setZoneStore(std::make_unique<CanaryZoneStore>());
    OtbmWriteOptions stOpts;
    stOpts.logical_output_path = dir / "real_world.otbm";
    stOpts.sidecars.house_file = "override-house.xml";
    stOpts.sidecars.spawn_monster_file = "override-monster.xml";
    stOpts.sidecars.spawn_npc_file = "override-npc.xml";
    const fs::path tmpPath = dir / "real_world.otbm.tmp.99999";
    require(OtbmWriter::write(tmpPath, staged, OtbmVersion::V5, &store,
                              OtbmConversionMode::None, OtbmWriteTarget::Otbm,
                              nullptr, stOpts)
                .success,
            "Staged write failed");
    const auto stH = OtbmReader::readHeader(tmpPath);
    require(stH.success && stH.zone_file == "real_world-zones.xml" &&
                stH.house_file == "override-house.xml" &&
                stH.monster_file == "override-monster.xml" &&
                stH.npc_file == "override-npc.xml",
            "P1-10: logical_output_path & OtbmSidecarOverrides mismatch");

    // CanaryZoneCodec must ignore legacy *-zone.xml and only detect *-zones.xml
    const fs::path zProbeDir = dir / "w2a_zone_probe";
    fs::create_directories(zProbeDir);
    writeText(zProbeDir / "legacy-zone.xml", R"(<zones><zone name="Old" zoneid="1"/></zones>)");
    CanaryZoneCodec canaryCodec;
    ZoneProbeContext probeCtx;
    probeCtx.otbm_path = zProbeDir / "legacy.otbm";
    probeCtx.stem = "legacy";
    require(canaryCodec.probe(probeCtx) == ProbeConfidence::None,
            "P1-10: CanaryZoneCodec must NOT auto-detect singular *-zone.xml");
    writeText(zProbeDir / "legacy-zones.xml", R"(<zones><zone name="New" zoneid="2"/></zones>)");
    require(canaryCodec.probe(probeCtx) == ProbeConfidence::SidecarAutoDetected,
            "P1-10: CanaryZoneCodec must detect canonical *-zones.xml");

    // P0-08: Unsafe sidecar paths in OTBM must NOT set has_ext_spawn_npc_file / has_ext_zone_file
    const fs::path unsafeP = dir / "w2a_unsafe_sidecar.otbm";
    {
      NodeFileWriteHandle w(unsafeP, "OTBM");
      writeHeader(w, OtbmVersion::V5, 4, 4);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtSpawnNpcFile));
      w.writeString("../evil-npc.xml");
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtZoneFile));
      w.writeString("../evil-zones.xml");
      writeFooter(w);
    }
    const auto uh = OtbmReader::readHeader(unsafeP);
    require(uh.success && !uh.version.has_ext_spawn_npc_file && !uh.version.has_ext_zone_file,
            "P0-08: Unsafe sidecar path must not set has_ext_* flags in readHeader");
    const auto ur = OtbmReader::read(unsafeP, &store);
    require(ur.success && !ur.version.has_ext_spawn_npc_file && !ur.version.has_ext_zone_file,
            "P0-08: Unsafe sidecar path must not set has_ext_* flags in read");
  }
}

inline void testW2AEdgeCasesFluidsWaypointsTownsCustomAndConverter(const fs::path &dir) {
  ItemDefinitionStore store = makeParityStore();
  {
    auto items = store.getItemTypes();
    ItemType vial;
    vial.server_id = 250;
    vial.client_id = 2500;
    vial.group = ItemGroup::Fluid;
    vial.name = "vial";
    ItemType splash;
    splash.server_id = 251;
    splash.client_id = 2501;
    splash.group = ItemGroup::Splash;
    splash.name = "splash";
    ItemType dupClient;
    dupClient.server_id = 1001;
    dupClient.client_id = 2000; // collides with server_id 200 -> client_id 2000
    dupClient.name = "dup_sign";
    items.push_back(vial);
    items.push_back(splash);
    items.push_back(dupClient);
    store.setItems(std::move(items));
  }

  // P1-05 (fluid/splash default 0), P1-16 (case-sensitive waypoints),
  // P2-10 (towns last-wins + empty name + (0,0,0)), P2-11 (house_id == 0 warning)
  {
    const fs::path p = dir / "w2a_fluids_wp_towns.otbm";
    {
      NodeFileWriteHandle w(p, "OTBM");
      writeHeader(w, OtbmVersion::V3, 3, 57);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(10); w.writeU16(10); w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
      w.writeU8(0); w.writeU8(0); w.writeU32(0); // P2-11: house_id == 0 warning
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(251); // inline splash without count
      w.startNode(static_cast<uint8_t>(OtbmNode::Item)); w.writeU16(250); w.endNode(); // child fluid without count
      w.endNode(); w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Towns));
      w.startNode(static_cast<uint8_t>(OtbmNode::Town));
      w.writeU32(1); w.writeString("OldName"); w.writeU16(10); w.writeU16(10); w.writeU8(7); w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Town));
      w.writeU32(1); w.writeString(""); w.writeU16(0); w.writeU16(0); w.writeU8(0); w.endNode();
      w.endNode();

      w.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
      w.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
      w.writeString("Boss"); w.writeU16(10); w.writeU16(10); w.writeU8(7); w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
      w.writeString("boss"); w.writeU16(12); w.writeU16(12); w.writeU8(7); w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
      w.writeString("Boss"); w.writeU16(14); w.writeU16(14); w.writeU8(7); w.endNode();
      w.endNode();
      writeFooter(w);
    }

    const auto r = OtbmReader::read(p, &store);
    require(r.success && r.map, "Fluids/WP/Towns read failed");
    const Tile *t = r.map->getTile(Position{10, 10, 7});
    require(t && t->getItemCount() == 2u &&
                t->getItem(0)->getSubtype() == LIQUID_NONE &&
                t->getItem(1)->getSubtype() == LIQUID_NONE,
            "P1-05: Fluid container & splash without OTBM_ATTR_COUNT must default to LIQUID_NONE (0)");
    const auto *town = r.map->getTown(1);
    require(town && town->name.empty() && town->temple_position == Position{0, 0, 0},
            "P2-10: Towns must use last-wins and allow empty name / (0,0,0)");
    require(r.waypoint_count == 2u,
            "P1-16: Waypoint dedup in OtbmFastMetaParser must be case-sensitive ('Boss' + 'boss' == 2)");
    bool sawHouseZeroWarn = false;
    for (const auto &warn : r.warnings) {
      if (warn.find("house_id 0") != std::string::npos) {
        sawHouseZeroWarn = true;
      }
    }
    require(sawHouseZeroWarn, "P2-11: OTBM_HOUSETILE with house_id == 0 must log a warning");
  }

  // P2-10: Canary strict < 8192 string check & raw 0xFD..0xFF diagnostic
  {
    ChunkedMap sm;
    sm.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4, std::string(8191, 'A'));
    auto *t = sm.getOrCreateTile(Position{2, 2, 7});
    t->setGround(std::make_unique<Item>(100));
    const auto wOk = OtbmWriter::write(dir / "w2a_str_8191.otbm", sm, OtbmVersion::V5, &store);
    require(wOk.success && wOk.diagnostics.oversized_strings == 0u &&
                wOk.diagnostics.non_utf8_0xfd_strings == 0u,
            "P2-10: 8191-byte string must NOT trigger Canary oversized_strings");

    sm.setDescription(std::string(8192, 'A'));
    auto it = std::make_unique<Item>(200);
    it->setText(std::string("bad\xFD""byte", 8));
    t->addItem(std::move(it));
    const auto wBad = OtbmWriter::write(dir / "w2a_str_8192.otbm", sm, OtbmVersion::V5, &store);
    require(wBad.success && wBad.diagnostics.oversized_strings >= 1u &&
                wBad.diagnostics.non_utf8_0xfd_strings >= 1u,
            "P2-10: 8192-byte string and raw 0xFD byte must trigger Canary diagnostics");
  }

  // P2-14: Data-driven CustomItemAttrRule loop (U8/U16/U32/StringU16, keyed & opaque)
  {
    static constexpr std::array<CustomItemAttrRule, 4> kCustomRules = {{
        {90, CustomAttrWireFormat::U8, "custom_u8"},
        {91, CustomAttrWireFormat::U16, "custom_u16"},
        {92, CustomAttrWireFormat::U32, "custom_u32"},
        {93, CustomAttrWireFormat::StringU16, ""}, // empty key -> opaque_attributes
    }};
    EffectiveFormatRules customRules =
        resolveFormatRules(MapFormatProfile{.server_family = ServerFamily::Tfs});
    customRules.custom_native_attrs = kCustomRules;

    ChunkedMap cm;
    cm.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "Custom");
    auto *t = cm.getOrCreateTile(Position{3, 3, 7});
    t->setGround(std::make_unique<Item>(100));
    auto it = std::make_unique<Item>(200);
    it->setGenericAttribute("custom_u8", int64_t{42});
    it->setGenericAttribute("custom_u16", int64_t{12345});
    it->setGenericAttribute("custom_u32", int64_t{0x12345678});
    it->addOpaqueAttribute(OpaqueTileAttribute{93, {0x03, 0x00, 'x', 'y', 'z'}});
    t->addItem(std::move(it));

    const fs::path cp = dir / "w2a_custom_attrs.otbm";
    OtbmWriteOptions wOpts;
    wOpts.rules = customRules;
    require(OtbmWriter::write(cp, cm, OtbmVersion::V3, &store, OtbmConversionMode::None,
                              OtbmWriteTarget::Otbm, nullptr, wOpts)
                .success,
            "P2-14: CustomItemAttrRule write failed");
    OtbmReadOptions rOpts;
    rOpts.client_data = &store;
    rOpts.rules = customRules;
    const auto cr = OtbmReader::read(cp, rOpts);
    require(cr.success && cr.map, "P2-14: CustomItemAttrRule read failed");
    const Item *ci = cr.map->getTile(Position{3, 3, 7})->getItem(0);
    require(*std::get_if<int64_t>(ci->getGenericAttribute("custom_u8")) == 42 &&
                *std::get_if<int64_t>(ci->getGenericAttribute("custom_u16")) == 12345 &&
                *std::get_if<int64_t>(ci->getGenericAttribute("custom_u32")) == 0x12345678 &&
                ci->getOpaqueAttributes().size() == 1u &&
                ci->getOpaqueAttributes()[0].attributeId == 93u &&
                ci->getOpaqueAttributes()[0].rawBytes ==
                    (std::vector<uint8_t>{0x03, 0x00, 'x', 'y', 'z'}),
            "P2-14: CustomItemAttrRule round-trip mismatch");
  }

  // P2-15 & P1-26: OtbmIdConverter deletes truncated output on reader error & tracks ambiguous ClientToServer
  {
    const fs::path truncIn = dir / "w2a_trunc_in.otbm";
    const fs::path truncOut = dir / "w2a_trunc_out.otbm";
    writeBytes(truncIn, {'O', 'T', 'B', 'M', 0xFE, 0x00, 1, 0, 0, 0, 64, 0, 64, 0,
                         3, 0, 0, 0, 57, 0, 0, 0, 0xFE, 0x02, 0xFE, 0x04, 1, 0}); // truncated!
    const auto bad = OtbmIdConverter::convert(truncIn, truncOut, ConversionDirection::ServerToClient, &store);
    require(!bad.success && !fs::exists(truncOut),
            "P2-15: OtbmIdConverter must fail and delete truncated output on reader error");

    ChunkedMap amb;
    amb.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "Amb");
    auto *t = amb.getOrCreateTile(Position{6, 6, 7});
    t->setGround(std::make_unique<Item>(1000)); // client_id 1000 -> unique server_id 100
    t->addItem(std::make_unique<Item>(2000));   // client_id 2000 -> ambiguous {200, 1001}
    const fs::path ambIn = dir / "w2a_amb_in.otbm";
    const fs::path ambOut = dir / "w2a_amb_out.otbm";
    require(OtbmWriter::write(ambIn, amb, OtbmVersion::V3, nullptr).success, "Amb write failed");
    const auto conv = OtbmIdConverter::convert(ambIn, ambOut, ConversionDirection::ClientToServer, &store);
    require(conv.success && conv.items_converted == 2u &&
                conv.ambiguous_client_to_server_count == 1u,
            "P1-26: OtbmIdConverter must report ambiguous_client_to_server_count == 1");
  }

  // P2-09: Zone-aware duplicate tiles (TFS 0x0040 last-wins vs first-non-empty-wins zone-only preservation)
  {
    const fs::path dupZ = dir / "w2a_dup_zone.otbm";
    {
      NodeFileWriteHandle w(dupZ, "OTBM");
      writeHeader(w, OtbmVersion::V3, 3, 57);
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(10); w.writeU16(10); w.writeU8(7);
      // Tile #1: TFS zone-only (flag 0x0040 + zero-terminated zone IDs: 7, 0)
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags));
      w.writeU32(0x0040u); w.writeU16(7u); w.writeU16(0u);
      w.endNode();
      // Tile #2 at same position: TFS zone 99 (zero-terminated) + ground 100
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags));
      w.writeU32(0x0040u); w.writeU16(99u); w.writeU16(0u);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Item)); w.writeU16(100);
      w.endNode(); w.endNode();
      writeFooter(w);
    }

    // Default LastDuplicateTileWins: zone 7 replaced by zone 99
    const auto rLast = OtbmReader::read(dupZ, &store);
    require(rLast.success && rLast.map && rLast.map->getTfsZoneStore() &&
                rLast.map->getTfsZoneStore()->getZoneIds(Position{10, 10, 7}) ==
                    (std::vector<uint16_t>{99u}),
            "P2-09: TFS duplicate tile (last-wins) must replace zone 7 with zone 99");

    // First-non-empty-wins: zone-only Tile #1 recognized as non-empty, keeps only zone 7
    OtbmReadOptions firstOpts;
    firstOpts.client_data = &store;
    auto rules = resolveFormatRules(MapFormatProfile{});
    rules.stack_quirks &= ~StackOrderQuirks::LastDuplicateTileWins;
    firstOpts.rules = rules;
    const auto rFirst = OtbmReader::read(dupZ, firstOpts);
    require(rFirst.success && rFirst.map && rFirst.map->getTfsZoneStore() &&
                rFirst.map->getTfsZoneStore()->getZoneIds(Position{10, 10, 7}) ==
                    (std::vector<uint16_t>{7u}) &&
                !rFirst.map->getTile(Position{10, 10, 7})->hasGround(),
            "P2-09: Zone-only tile must be recognized as non-empty under first-non-empty-wins");
  }
}

} // namespace OtbmParityTest
