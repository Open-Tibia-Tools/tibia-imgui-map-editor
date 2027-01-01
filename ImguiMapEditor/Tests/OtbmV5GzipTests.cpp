#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/HouseXmlReader.h"
#include "IO/HouseXmlWriter.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/ZonesXmlReader.h"
#include "IO/ZonesXmlWriter.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/TestEntry.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* name) : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

ItemDefinitionStore makeStore() {
    ItemDefinitionStore store;
    ItemType ground;
    ground.server_id = 100;
    ground.client_id = 1000;
    ground.group = ItemGroup::Ground;
    ground.name = "grass";

    ItemType rune;
    rune.server_id = 200;
    rune.client_id = 2000;
    rune.name = "charged rune";
    rune.flags = ItemFlag::ClientCharges;

    ItemType extended;
    extended.server_id = 70000;
    extended.client_id = 70001;
    extended.name = "extended statue";

    store.setItems({ground, rune, extended});
    return store;
}

std::unique_ptr<ChunkedMap> buildOtbm5Map(const ItemDefinitionStore& store, bool compressed) {
    auto map = std::make_unique<ChunkedMap>();
    map->createNew(256, 256, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0,
                   "OTBM 5 synthetic test");
    {
        auto prof = map->getFormatProfile();
        prof.compress_gzip = compressed;
        map->setFormatProfile(prof);
    }
    map->setSpawnFile("world-monster.xml");
    map->setNpcFile("world-npc.xml");
    map->setHouseFile("world-house.xml");
    map->setZoneFile("world-zones.xml");

    map->addZone(1, "Boss Room");
    map->addZone(42, "Safe Haven");
    map->addTown(1, "Thais", Position{100, 100, 7});
    map->addWaypoint("NorthGate", Position{101, 100, 7});

    auto house = std::make_unique<House>(10);
    house->name = "Guild Hall";
    house->town_id = 1;
    house->rent = 5000;
    house->entry_position = Position{102, 100, 7};
    map->addHouse(std::move(house));

    auto* t1 = map->getOrCreateTile(Position{100, 100, 7});
    auto g1 = std::make_unique<Item>(100);
    g1->setType(store.getItemTypeByServerId(100));
    t1->setGround(std::move(g1));
    auto* zs = map->getCanaryZoneStore();
    zs->addZoneId(Position{100, 100, 7}, 1);
    zs->addZoneId(Position{100, 100, 7}, 42);

    auto rune = std::make_unique<Item>(200);
    rune->setType(store.getItemTypeByServerId(200));
    rune->setCharges(1200);
    rune->setActionId(4321);
    rune->setUniqueId(8765);
    rune->setText("Arcane");
    rune->setDescription("High charges");
    rune->setTier(3); // Omitted in Canary/Crystal strict 9-attr OTBM
    t1->addItem(std::move(rune));

    t1->setSpawn(std::make_unique<Spawn>(Position{100, 100, 7}, 3));
    auto monster = std::make_unique<Creature>("Dragon", 120, 1, false);
    monster->setPosition(Position{100, 100, 7});
    t1->setCreature(std::move(monster));

    auto* t2 = map->getOrCreateTile(Position{101, 100, 7});
    auto g2 = std::make_unique<Item>(100);
    g2->setType(store.getItemTypeByServerId(100));
    t2->setGround(std::move(g2));
    t2->setHouseId(10);
    zs->addZoneId(Position{101, 100, 7}, 42);
    auto npc = std::make_unique<Creature>("Sam", 60, 2, true);
    npc->setPosition(Position{101, 100, 7});
    t2->setCreature(std::move(npc));

    return map;
}

void verifyLoadedOtbm5(const fs::path& mapPath, const ItemDefinitionStore& store, bool expectCompressed) {
    require(GzipCodec::isGzipFile(mapPath) == expectCompressed,
            "Unexpected GZIP compression state for " + mapPath.string());

    const auto hdr = OtbmReader::readHeader(mapPath);
    require(hdr.success, "OtbmReader::readHeader failed: " + hdr.error);
    require(hdr.is_compressed == expectCompressed && hdr.version.is_compressed == expectCompressed,
            "Header is_compressed mismatch");
    require(hdr.version.raw_version == 4 && hdr.version.otbm_version == 4,
            "Header raw_version/otbm_version should be 4");
    require(hdr.version.displayVersion() == 5, "Header displayVersion should be 5");
    require(hdr.monster_file == "world-monster.xml", "Header monster_file mismatch");
    require(hdr.npc_file == "world-npc.xml", "Header npc_file mismatch");
    require(hdr.zone_file == "world-zones.xml", "Header zone_file mismatch");
    require(hdr.house_file == "world-house.xml", "Header house_file mismatch");

    const auto readRes = OtbmReader::read(mapPath, &store);
    require(readRes.success && readRes.map != nullptr, "OtbmReader::read failed: " + readRes.error);
    require(readRes.is_compressed == expectCompressed, "ReadResult is_compressed mismatch");

    ChunkedMap& loaded = *readRes.map;
    require(loaded.isCompressed() == expectCompressed, "ChunkedMap::isCompressed mismatch");
    require(loaded.getSpawnFile() == "world-monster.xml", "Loaded spawn/monster file mismatch");
    require(loaded.getNpcFile() == "world-npc.xml", "Loaded npc file mismatch");
    require(loaded.getZoneFile() == "world-zones.xml", "Loaded zone file mismatch");

    const fs::path dir = mapPath.parent_path();
    const auto zonesRes = ZonesXmlReader::read(dir / loaded.getZoneFile(), loaded);
    require(zonesRes.success && zonesRes.zones_loaded == 2, "ZonesXmlReader failed");
    require(loaded.getZoneName(1) == "Boss Room" && loaded.getZoneName(42) == "Safe Haven",
            "Loaded zone names mismatch");

    const auto monRes = SpawnXmlReader::read(dir / loaded.getSpawnFile(), loaded, SpawnKindFilter::MonstersOnly);
    require(monRes.success && monRes.creatures_loaded == 1, "Monster SpawnXmlReader failed");

    const auto npcRes = SpawnXmlReader::read(dir / loaded.getNpcFile(), loaded, SpawnKindFilter::NpcsOnly);
    require(npcRes.success && npcRes.creatures_loaded == 1, "NPC SpawnXmlReader failed");

    const auto houseRes = HouseXmlReader::read(dir / loaded.getHouseFile(), loaded);
    require(houseRes.success && houseRes.houses_loaded == 1, "HouseXmlReader failed");

    const Tile* lt1 = loaded.getTile(Position{100, 100, 7});
    const auto* lzs = loaded.getCanaryZoneStore();
    require(lt1 != nullptr && lzs && lzs->hasZoneId(Position{100, 100, 7}, 1) &&
            lzs->hasZoneId(Position{100, 100, 7}, 42), "Tile 1 zone IDs mismatch");
    require(lt1->getItemCount() == 1, "Tile 1 item count mismatch");
    const Item* lrune = lt1->getItem(0);
    require(lrune->getServerId() == 200, "Tile 1 rune serverId mismatch");
    require(lrune->getCharges() == 1200, "Tile 1 uint16_t charges (>255) mismatch");
    require(lrune->getActionId() == 4321 && lrune->getUniqueId() == 8765, "Tile 1 aid/uid mismatch");
    require(lrune->getText() == "Arcane" && lrune->getDescription() == "High charges", "Tile 1 text/desc mismatch");
    require(lrune->getTier() == 0, "Canary/Crystal OTBM 5 omits Tier (strict 9-attr)");
    require(lt1->getCreature() != nullptr && !lt1->getCreature()->is_npc &&
            lt1->getCreature()->name == "Dragon", "Monster creature mismatch");

    const Tile* lt2 = loaded.getTile(Position{101, 100, 7});
    require(lt2 != nullptr && lt2->getHouseId() == 10 &&
            lzs->hasZoneId(Position{101, 100, 7}, 42), "Tile 2 house/zone mismatch");
    require(lt2->getCreature() != nullptr && lt2->getCreature()->is_npc &&
            lt2->getCreature()->name == "Sam", "NPC creature mismatch");
}

void testOtbm5UncompressedAndGzip(const fs::path& rootDir, const ItemDefinitionStore& store) {
    // 1. Uncompressed via MapSavingService
    const fs::path plainDir = rootDir / "plain";
    fs::create_directories(plainDir);
    auto plainMap = buildOtbm5Map(store, false);
    MapSavingService saver(nullptr, nullptr);
    const auto saveRes = saver.save(plainDir / "world.otbm", *plainMap);
    require(saveRes.success, "MapSavingService OTBM 5 uncompressed failed: " + saveRes.error);
    verifyLoadedOtbm5(plainDir / "world.otbm", store, false);

    // 2. GZIP-compressed via MapSavingService + direct OtbmWriter/XML writers check
    const fs::path gzDir = rootDir / "gzip";
    fs::create_directories(gzDir);
    auto gzMap = buildOtbm5Map(store, true);
    const auto gzSaveRes = saver.save(gzDir / "world.otbm", *gzMap);
    require(gzSaveRes.success, "MapSavingService OTBM 5 GZIP failed: " + gzSaveRes.error);
    verifyLoadedOtbm5(gzDir / "world.otbm", store, true);

    // Explicit OtbmWriter + ZonesXmlWriter + SpawnXmlWriter check
    const fs::path directDir = rootDir / "direct_gz";
    fs::create_directories(directDir);
    const fs::path directMap = directDir / "world.otbm";
    const auto wRes = OtbmWriter::write(directMap, *gzMap, OtbmVersion::V5, &store);
    require(wRes.success, "OtbmWriter V5 GZIP failed: " + wRes.error);
    require(ZonesXmlWriter::write(directDir / "world-zones.xml", *gzMap), "ZonesXmlWriter failed");
    const auto gzRules = resolveFormatRules(
        gzMap->getFormatProfile(), nullptr,
        gzMap->getVersion().items_major_version,
        gzMap->getVersion().items_minor_version);
    require(SpawnXmlWriter::write(
                directDir / "world-monster.xml", *gzMap,
                SpawnWriteOptions{.filter = SpawnKindFilter::MonstersOnly,
                                  .rules = gzRules})
                .success,
            "SpawnXmlWriter MonstersOnly failed");
    require(SpawnXmlWriter::write(
                directDir / "world-npc.xml", *gzMap,
                SpawnWriteOptions{.filter = SpawnKindFilter::NpcsOnly,
                                  .rules = gzRules})
                .success,
            "SpawnXmlWriter NpcsOnly failed");
    require(HouseXmlWriter::write(directDir / "world-house.xml", *gzMap),
            "HouseXmlWriter failed");
    verifyLoadedOtbm5(directMap, store, true);
}

void testExtendedServerIdV5Strict(const fs::path& rootDir, const ItemDefinitionStore& store) {
    require(store.getItemTypeByServerId(70000) != nullptr, "ItemDefinitionStore uint32 server_id lookup failed");
    require(store.getItemTypeByClientId(70001) != nullptr, "ItemDefinitionStore uint32 client_id lookup failed");

    // V5 Canary/Crystal strict 9-attr: native u16 IDs only; >65535 warns and writes 0; tier omitted
    ChunkedMap v5Map;
    v5Map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4, "V5 Strict");
    auto* tV5 = v5Map.getOrCreateTile(Position{12, 12, 7});
    tV5->setGround(std::make_unique<Item>(100));
    auto nativeItem = std::make_unique<Item>(200);
    nativeItem->setCharges(1200);
    nativeItem->setTier(3);
    tV5->addItem(std::move(nativeItem));
    auto overItem = std::make_unique<Item>(70000);
    tV5->addItem(std::move(overItem));

    const fs::path v5Path = rootDir / "v5_ids.otbm";
    const auto wRes = OtbmWriter::write(v5Path, v5Map, OtbmVersion::V5, &store);
    require(wRes.success && !wRes.warnings.empty(),
            "V5 strict write should succeed with warning for >65535 item ID");
    const auto v5Read = OtbmReader::read(v5Path, &store);
    require(v5Read.success && v5Read.map, "V5 strict read failed");
    const Tile* ltV5 = v5Read.map->getTile(Position{12, 12, 7});
    require(ltV5 && ltV5->getItemCount() == 2, "V5 strict items missing");
    bool sawNative = false;
    bool sawZeroFallback = false;
    for (const auto& it : ltV5->getItems()) {
        if (it->getServerId() == 200 && it->getCharges() == 1200 && it->getTier() == 0) sawNative = true;
        if (it->getServerId() == 0) sawZeroFallback = true;
    }
    require(sawNative, "V5 strict native serverId/charges/omitted-tier mismatch");
    require(sawZeroFallback, "V5 strict must write 0 for >65535 item IDs");
}

void testOtbmIdConverterGzipV5(const fs::path& rootDir, const ItemDefinitionStore& store) {
    auto map = buildOtbm5Map(store, true);
    const fs::path srcPath = rootDir / "conv_in.otbm";
    const fs::path clientPath = rootDir / "conv_client.otbm";
    const fs::path serverPath = rootDir / "conv_server.otbm";
    require(OtbmWriter::write(srcPath, *map, OtbmVersion::V5, &store).success, "conv_in write failed");

    const auto toClient = OtbmIdConverter::convert(srcPath, clientPath, ConversionDirection::ServerToClient, &store);
    require(toClient.success && toClient.items_converted >= 2,
            "OtbmIdConverter ServerToClient failed: " + toClient.error);
    require(GzipCodec::isGzipFile(clientPath), "OtbmIdConverter did not preserve GZIP compression");

    const auto hdr = OtbmReader::readHeader(clientPath);
    require(hdr.success && hdr.is_compressed && hdr.version.displayVersion() == 5,
            "Converted GZIP header check failed");
    require(hdr.npc_file == "world-npc.xml" && hdr.zone_file == "world-zones.xml",
            "OtbmIdConverter did not preserve ExtSpawnNpcFile/ExtZoneFile");

    const auto readClient = OtbmReader::read(clientPath, nullptr);
    require(readClient.success && readClient.map, "Converted GZIP read failed");
    const Tile* lt1 = readClient.map->getTile(Position{100, 100, 7});
    require(lt1 && lt1->getGround() && lt1->getGround()->getServerId() == 1000,
            "Converted ground ID should be 1000");
    require(lt1->getItemCount() == 1 && lt1->getItem(0)->getServerId() == 2000,
            "Converted item ID should be 2000");
    const auto* czs = readClient.map->getCanaryZoneStore();
    require(czs && czs->hasZoneId(Position{100, 100, 7}, 1) &&
            czs->hasZoneId(Position{100, 100, 7}, 42),
            "OtbmIdConverter did not preserve TileZone");

    const auto toServer = OtbmIdConverter::convert(clientPath, serverPath, ConversionDirection::ClientToServer, &store);
    require(toServer.success && toServer.items_converted >= 2, "OtbmIdConverter ClientToServer failed");
    const auto readServer = OtbmReader::read(serverPath, &store);
    require(readServer.success && readServer.map, "Round-trip converted read failed");
    const Tile* srvTile = readServer.map->getTile(Position{100, 100, 7});
    require(srvTile && srvTile->getGround()->getServerId() == 100 && srvTile->getItem(0)->getServerId() == 200,
            "ClientToServer round-trip IDs mismatch");
}

void testHistoryUndoRedoV5(const ItemDefinitionStore& store) {
    ChunkedMap map;
    map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    map.setZoneStore(std::make_unique<CanaryZoneStore>());
    auto* zs = map.getCanaryZoneStore();
    const Position pos{20, 20, 7};
    HistoryManager history;

    history.beginOperation("Place V5 Tile", ActionType::Draw);
    history.recordTileBefore(pos, map.getTile(pos));
    history.recordZonePositionBefore(&map, pos);

    auto* tile = map.getOrCreateTile(pos);
    zs->addZoneId(pos, 7);
    zs->addZoneId(pos, 99);
    auto item = std::make_unique<Item>(70000);
    item->setClientId(70001);
    item->setCharges(1200);
    tile->addItem(std::move(item));
    auto npc = std::make_unique<Creature>("Oracle", 60, 2, true);
    npc->setPosition(pos);
    tile->setCreature(std::move(npc));

    history.endOperation(&map);

    require(!history.undo(&map, &store).empty(), "History undo failed");
    require(map.getTile(pos) == nullptr && !zs->hasDataAt(pos), "Tile/zones should clear after undo");

    require(!history.redo(&map, &store).empty(), "History redo failed");
    const Tile* restored = map.getTile(pos);
    require(restored != nullptr, "Tile missing after redo");
    require(zs->hasZoneId(pos, 7) && zs->hasZoneId(pos, 99), "Undo/redo lost CanaryZoneStore IDs");
    require(restored->getItemCount() == 1, "Undo/redo lost item");
    const Item* rItem = restored->getItem(0);
    require(rItem->getServerId() == 70000 && rItem->getClientId() == 70001,
            "Undo/redo lost uint32_t item IDs");
    require(rItem->getCharges() == 1200, "Undo/redo lost uint16_t charges (>255)");
    require(restored->getCreature() != nullptr && restored->getCreature()->is_npc &&
            restored->getCreature()->name == "Oracle", "Undo/redo lost Creature::is_npc");
}

void testItemDefinitionResolverProtobuf() {
    DatResult dat;
    dat.success = true;
    ClientItem ci;
    ci.id = 70001;
    ci.name = "Proto Rune";
    ci.has_charges = true;
    ci.usable = true;
    dat.items.push_back(ci);

    const auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, dat);
    require(resolved.size() == 1, "Protobuf resolver item count mismatch");
    require(resolved[0].server_id == 70001 && resolved[0].client_id == 70001,
            "Protobuf resolver should set server_id == client_id");
    require(hasFlag(resolved[0].flags, ItemFlag::ClientCharges),
            "Protobuf resolver should map has_charges to ItemFlag::ClientCharges");
}

uint32_t independentCrc32(const std::vector<uint8_t>& bytes) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : bytes) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            const uint32_t mask = static_cast<uint32_t>(-(static_cast<int32_t>(crc & 1u)));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

std::vector<uint8_t> readBinaryFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    require(in.good(), "Failed to read binary file: " + p.string());
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

uint32_t readLeU32(const std::vector<uint8_t>& data, size_t offset) {
    return static_cast<uint32_t>(data[offset]) |
           (static_cast<uint32_t>(data[offset + 1]) << 8) |
           (static_cast<uint32_t>(data[offset + 2]) << 16) |
           (static_cast<uint32_t>(data[offset + 3]) << 24);
}

void testParallelGzipAndTileAreaParity(const fs::path& rootDir,
                                       const ItemDefinitionStore& store) {
    // 1. Multi-block (> 5 MiB) NodeFileWriteHandle single-member RFC 1952 GZIP
    // with escape bytes (0xFD, 0xFE, 0xFF) spanning 3 x 2 MiB blocks.
    const fs::path rawNode = rootDir / "multi_block_raw.otbm";
    const fs::path gzNode = rootDir / "multi_block_gz.otbm";
    {
        NodeFileWriteHandle wrPlain(rawNode, "OTBM", false);
        NodeFileWriteHandle wrGz(gzNode, "OTBM", true);
        require(wrPlain.isOk() && wrGz.isOk(), "Failed opening multi-block writers");
        std::vector<uint8_t> payload(520u * 1024u);
        for (size_t i = 0; i < payload.size(); ++i) {
            payload[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
        }
        payload[100] = NODE_ESCAPE;
        payload[101] = NODE_START;
        payload[102] = NODE_END;
        for (int b = 0; b < 11; ++b) {
            wrPlain.startNode(4);
            wrPlain.writeRAW(payload.data(), payload.size());
            wrPlain.endNode();
            wrGz.startNode(4);
            wrGz.writeRAW(payload.data(), payload.size());
            wrGz.endNode();
        }
        wrPlain.close();
        wrGz.close();
        require(wrPlain.isOk() && wrGz.isOk(), "Multi-block writer close failed");
    }

    const auto plainBytes = readBinaryFile(rawNode);
    const auto gzBytes = readBinaryFile(gzNode);
    require(plainBytes.size() > 5u * 1024u * 1024u,
            "Multi-block GZIP payload must exceed 5 MiB");
    require(gzBytes.size() >= 18u && gzBytes[0] == 0x1Fu && gzBytes[1] == 0x8Bu &&
                gzBytes[2] == 0x08u && gzBytes[3] == 0x00u,
            "Parallel GZIP output must start with RFC 1952 header 1F 8B 08 00");
    const uint32_t expectedCrc = independentCrc32(plainBytes);
    const uint32_t trailerCrc = readLeU32(gzBytes, gzBytes.size() - 8u);
    const uint32_t trailerSize = readLeU32(gzBytes, gzBytes.size() - 4u);
    require(trailerCrc == expectedCrc,
            "Parallel single-member GZIP CRC32 trailer mismatch");
    require(trailerSize == static_cast<uint32_t>(plainBytes.size() & 0xFFFFFFFFu),
            "Parallel single-member GZIP ISIZE trailer mismatch");

    std::vector<uint8_t> inflated;
    std::string gzErr;
    require(GzipCodec::decompressFile(gzNode, inflated, gzErr),
            "GzipCodec::decompressFile failed on parallel GZIP: " + gzErr);
    require(inflated == plainBytes,
            "Parallel GZIP decompressed stream does not match uncompressed bytes");

    // 2. Parallel OTBM_TILE_AREA writer (>= 24 areas) + zones + byte-exactness + cancel
    ChunkedMap map;
    map.createNew(8192, 4096, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4,
                  "Parallel tile areas");
    {
        auto prof = map.getFormatProfile();
        prof.compress_gzip = true;
        map.setFormatProfile(prof);
    }
    map.setZoneFile("areas-zones.xml");
    auto* zs = map.getCanaryZoneStore();
    for (int ax = 0; ax < 6; ++ax) {
        for (int ay = 0; ay < 4; ++ay) {
            const Position p{ax * 256 + 10, ay * 256 + 12, 7};
            auto* t = map.getOrCreateTile(p);
            auto g = std::make_unique<Item>(100);
            g->setType(store.getItemTypeByServerId(100));
            t->setGround(std::move(g));
            if ((ax + ay) % 3 == 0 && zs) {
                zs->addZoneId(p, static_cast<uint16_t>(ax * 10 + ay + 1));
            }
        }
    }

    const fs::path areaPlain = rootDir / "areas_plain.otbm";
    const fs::path areaGz = rootDir / "areas_gz.otbm";
    OtbmWriteOptions plainOpts;
    plainOpts.compress_gzip = false;
    OtbmWriteOptions gzOpts;
    gzOpts.compress_gzip = true;
    const auto rp = OtbmWriter::write(areaPlain, map, OtbmVersion::V5, &store,
                                      OtbmConversionMode::None,
                                      OtbmWriteTarget::Otbm, nullptr, plainOpts);
    const auto rg = OtbmWriter::write(areaGz, map, OtbmVersion::V5, &store,
                                      OtbmConversionMode::None,
                                      OtbmWriteTarget::Otbm, nullptr, gzOpts);
    require(rp.success && rg.success && rp.tiles_written == 24u &&
                rg.tiles_written == 24u,
            "Parallel TileArea write failed");
    std::vector<uint8_t> areaInflated;
    require(GzipCodec::decompressFile(areaGz, areaInflated, gzErr) &&
                areaInflated == readBinaryFile(areaPlain),
            "Parallel TileArea GZIP output must match uncompressed output byte-for-byte");

    // Cooperative cancel mid-write on multi-TileArea GZIP
    std::atomic<int> progress_calls{0};
    OtbmWriteOptions cancelOpts;
    cancelOpts.compress_gzip = true;
    cancelOpts.is_cancelled = [&]() {
        return progress_calls.load(std::memory_order_relaxed) >= 1;
    };
    const auto rc = OtbmWriter::write(
        rootDir / "areas_cancel.otbm", map, OtbmVersion::V5, &store,
        OtbmConversionMode::None, OtbmWriteTarget::Otbm,
        [&](int pct, const std::string&) {
            if (pct >= 15) {
                progress_calls.fetch_add(1, std::memory_order_relaxed);
            }
        },
        cancelOpts);
    require(!rc.success && rc.error == "Cancelled",
            "Cooperative cancel during parallel TileArea write must return Cancelled");
}

void testSpatialSpawnClaimAndLargeRadius(const fs::path& rootDir) {
    ChunkedMap map;
    map.createNew(1024, 1024, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4);
    const auto rules = resolveFormatRules(map.getFormatProfile(), nullptr, 4, 4);

    // Two overlapping monster spawns: (100,100,7) precedes (102,100,7) in Position::operator<.
    // Shared monster at (101,100,7) must be claimed by (100,100,7).
    // Co-located Monster + NPC at (101,100,7) must emit to their respective split files.
    auto putCreatureTile = [&](Position p) -> Tile* {
        auto* t = map.getOrCreateTile(p);
        t->setGround(std::make_unique<Item>(100));
        return t;
    };
    putCreatureTile({100, 100, 7})->setSpawn(std::make_unique<Spawn>(Position{100, 100, 7}, 2, SpawnKind::Monster | SpawnKind::Npc));
    putCreatureTile({102, 100, 7})->setSpawn(std::make_unique<Spawn>(Position{102, 100, 7}, 2, SpawnKind::Monster));
    Tile* shared = putCreatureTile({101, 100, 7});
    shared->setMonster(std::make_unique<Creature>("Orc", 60, 0, false));
    shared->setNpc(std::make_unique<Creature>("Guide", 60, 2, true));
    putCreatureTile({100, 101, 7})->setMonster(std::make_unique<Creature>("Rat", 60, 0, false));
    putCreatureTile({103, 100, 7})->setMonster(std::make_unique<Creature>("Wolf", 60, 0, false));

    // Large radius (> 256 chunk bounding box) triggers sorted floor fallback path.
    putCreatureTile({500, 500, 7})->setSpawn(std::make_unique<Spawn>(Position{500, 500, 7}, 400, SpawnKind::Monster));
    putCreatureTile({880, 500, 7})->setMonster(std::make_unique<Creature>("Dragon", 90, 1, false));

    const fs::path monXml = rootDir / "spatial-monster.xml";
    const fs::path npcXml = rootDir / "spatial-npc.xml";
    const auto rm = SpawnXmlWriter::write(monXml, map, {.filter = SpawnKindFilter::MonstersOnly, .rules = rules});
    const auto rn = SpawnXmlWriter::write(npcXml, map, {.filter = SpawnKindFilter::NpcsOnly, .rules = rules});
    require(rm.success && rm.creatures_written == 4u && rn.success && rn.creatures_written == 1u,
            "Spatial spawn writer creature counts mismatch");

    const auto monTextBytes = readBinaryFile(monXml);
    const std::string monText(monTextBytes.begin(), monTextBytes.end());
    const auto s1 = monText.find("centerx=\"100\"");
    const auto s2 = monText.find("centerx=\"102\"");
    const auto s3 = monText.find("centerx=\"500\"");
    require(s1 != std::string::npos && s2 != std::string::npos && s3 != std::string::npos &&
                s1 < s2 && s2 < s3,
            "Spawns must be emitted in Position::operator< order");
    const auto ratPos = monText.find("name=\"Rat\"");
    const auto orcPos = monText.find("name=\"Orc\"");
    const auto wolfPos = monText.find("name=\"Wolf\"");
    const auto dragonPos = monText.find("name=\"Dragon\"");
    require(ratPos > s1 && ratPos < orcPos && orcPos < s2,
            "First spawn must emit Rat (x=100) before shared Orc (x=101)");
    require(wolfPos > s2 && wolfPos < s3 && dragonPos > s3,
            "Second spawn must keep Wolf only; large-radius spawn must claim Dragon");
}

} // namespace

#include "OtbmV5SpawnSchemaTests.h"

TME_TEST_MAIN(OtbmV5GzipTests) {
    try {
        TempDirGuard tmp("tme-otbm-v5-gzip-tests");
        const ItemDefinitionStore store = makeStore();
        testOtbm5UncompressedAndGzip(tmp.path, store);
        testExtendedServerIdV5Strict(tmp.path, store);
        testOtbmIdConverterGzipV5(tmp.path, store);
        testHistoryUndoRedoV5(store);
        testItemDefinitionResolverProtobuf();
        testParallelGzipAndTileAreaParity(tmp.path, store);
        testSpatialSpawnClaimAndLargeRadius(tmp.path);
        testOtbm5SpawnKindAndCreatureAlternatives(tmp.path);
        std::cout << "OtbmV5GzipTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "OtbmV5GzipTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
