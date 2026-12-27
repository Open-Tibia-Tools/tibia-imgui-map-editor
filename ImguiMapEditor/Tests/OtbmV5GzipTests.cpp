#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/ZonesXmlReader.h"
#include "IO/ZonesXmlWriter.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapSavingService.h"
#include <chrono>
#include <cstdint>
#include <cstdlib>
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
    map->setCompressed(compressed);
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
    rune->setTier(3); // Encoded via AttributeMap (128) on Canary; omitted in strict Crystal mode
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
    require(lrune->getTier() == 3, "Canary OTBM 5 (use_attribute_map=true) must round-trip Tier via AttributeMap");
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
    require(SpawnXmlWriter::write(directDir / "world-monster.xml", *gzMap, SpawnKindFilter::MonstersOnly),
            "SpawnXmlWriter MonstersOnly failed");
    require(SpawnXmlWriter::write(directDir / "world-npc.xml", *gzMap, SpawnKindFilter::NpcsOnly),
            "SpawnXmlWriter NpcsOnly failed");
    require(OtbmWriter::writeHouses(directDir / "world-house.xml", *gzMap), "OtbmWriter::writeHouses failed");
    verifyLoadedOtbm5(directMap, store, true);
}

void testExtendedServerIdV4AndV5(const fs::path& rootDir, const ItemDefinitionStore& store) {
    require(store.getItemTypeByServerId(70000) != nullptr, "ItemDefinitionStore uint32 server_id lookup failed");
    require(store.getItemTypeByClientId(70001) != nullptr, "ItemDefinitionStore uint32 client_id lookup failed");

    // Canary V4 (use_attribute_map=true): server_id > 65535 uses 0 in u16 slot + "serverId" in AttributeMap
    ChunkedMap v4Map;
    v4Map.createNew(64, 64, 1340, static_cast<uint32_t>(OtbmVersion::V4), 3, 60, "V4 Extended ID");
    v4Map.setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V4,
        .use_attribute_map = true,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
    });
    auto* tV4 = v4Map.getOrCreateTile(Position{10, 10, 7});
    tV4->setGround(std::make_unique<Item>(100));
    auto extV4 = std::make_unique<Item>(70000);
    extV4->setType(store.getItemTypeByServerId(70000));
    extV4->setCharges(1200);
    tV4->addItem(std::move(extV4));

    const fs::path v4Path = rootDir / "v4_extended.otbm";
    require(OtbmWriter::write(v4Path, v4Map, OtbmVersion::V4, &store).success, "V4 write failed");
    const auto v4Read = OtbmReader::read(v4Path, &store);
    require(v4Read.success && v4Read.map, "V4 read failed");
    const Tile* ltV4 = v4Read.map->getTile(Position{10, 10, 7});
    require(ltV4 && ltV4->getItemCount() == 1, "V4 extended item missing");
    const Item* lExt = ltV4->getItem(0);
    require(lExt->getServerId() == 70000 && lExt->getType() == store.getItemTypeByServerId(70000),
            "V4 serverId AttributeMap fallback failed");
    require(lExt->getCharges() == 1200, "V4 AttributeMap charges mismatch");

    // V5 Canary strict (use_attribute_map=false / Crystal mode): native u16 IDs only, no AttributeMap
    ChunkedMap v5Map;
    v5Map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0, "V5 Strict");
    {
        auto strictProfile = v5Map.getFormatProfile();
        strictProfile.use_attribute_map = false;
        v5Map.setFormatProfile(strictProfile);
    }
    auto* tV5 = v5Map.getOrCreateTile(Position{12, 12, 7});
    tV5->setGround(std::make_unique<Item>(100));
    auto nativeItem = std::make_unique<Item>(200);
    nativeItem->setCharges(1200);
    nativeItem->setTier(3);
    tV5->addItem(std::move(nativeItem));
    auto overItem = std::make_unique<Item>(70000);
    tV5->addItem(std::move(overItem));

    const fs::path v5Path = rootDir / "v5_ids.otbm";
    require(OtbmWriter::write(v5Path, v5Map, OtbmVersion::V5, &store).success, "V5 strict write failed");
    const auto v5Read = OtbmReader::read(v5Path, &store);
    require(v5Read.success && v5Read.map, "V5 strict read failed");
    const Tile* ltV5 = v5Read.map->getTile(Position{12, 12, 7});
    require(ltV5 && ltV5->getItemCount() == 2, "V5 strict items missing");
    bool sawNative = false;
    bool sawZeroFallback = false;
    for (const auto& it : ltV5->getItems()) {
        if (it->getServerId() == 200 && it->getCharges() == 1200 && it->getTier() == 0) sawNative = true;
        if (it->getServerId() == 0 && !it->getGenericAttribute("serverId")) sawZeroFallback = true;
    }
    require(sawNative, "V5 strict native serverId/charges/omitted-tier mismatch");
    require(sawZeroFallback, "V5 strict (use_attribute_map=false) must omit AttributeMap for >65535 IDs");

    // V5 Canary full (use_attribute_map=true): AttributeMap (128) preserves >65535 IDs and tier (P0-04)
    {
        auto fullProfile = v5Map.getFormatProfile();
        fullProfile.use_attribute_map = true;
        v5Map.setFormatProfile(fullProfile);
    }
    const fs::path v5FullPath = rootDir / "v5_full_attrmap.otbm";
    require(OtbmWriter::write(v5FullPath, v5Map, OtbmVersion::V5, &store).success, "V5 full write failed");
    const auto v5FullRead = OtbmReader::read(v5FullPath, &store);
    require(v5FullRead.success && v5FullRead.map, "V5 full read failed");
    const Tile* ltV5Full = v5FullRead.map->getTile(Position{12, 12, 7});
    require(ltV5Full && ltV5Full->getItemCount() == 2, "V5 full items missing");
    require(ltV5Full->getItem(0)->getTier() == 3 && ltV5Full->getItem(1)->getServerId() == 70000,
            "V5 Canary full (use_attribute_map=true) must preserve tier & serverId=70000 via AttributeMap");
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

fs::path resolveTestyDir() {
    fs::path testyDir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
    char* raw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
        if (*raw != '\0') testyDir = raw;
        std::free(raw);
    }
#else
    if (const char* envDir = std::getenv("TME_TESTY_DIR")) {
        if (*envDir != '\0') testyDir = envDir;
    }
#endif
    return testyDir;
}

void testConditionalTesty() {
    const fs::path testyDir = resolveTestyDir();
    if (!fs::exists(testyDir)) {
        std::cout << "[OtbmV5GzipTests] Skipping Testy checks (dir not found)\n";
        return;
    }

    const fs::path client1525 = testyDir / "tibia-client-15.25.0a00a0";
    const fs::path worldOtbm = client1525 / "world.otbm";
    if (fs::exists(worldOtbm)) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto hdr = OtbmReader::readHeader(worldOtbm);
        require(hdr.success, "Testy 15.25 readHeader failed: " + hdr.error);
        require(hdr.version.displayVersion() == 5, "Testy 15.25 displayVersion != 5");
        require(hdr.is_compressed, "Testy 15.25 world.otbm should be compressed");
        require(hdr.monster_file == "world-monster.xml", "Testy 15.25 monster_file mismatch");
        require(hdr.npc_file == "world-npc.xml", "Testy 15.25 npc_file mismatch");
        require(hdr.zone_file == "world-zones.xml", "Testy 15.25 zone_file mismatch");

        ItemDefinitionStore store;
        const fs::path catalogPath = client1525 / "assets" / "catalog-content.json";
        if (fs::exists(catalogPath)) {
            std::string err;
            CatalogContentDocument catDoc;
            require(CatalogContentCodec::loadFromFile(catalogPath, catDoc, err),
                    "Testy catalog load failed: " + err);
            const auto appFile = catDoc.appearancesFile();
            require(appFile.has_value(), "Testy catalog missing appearances file");
            ProtobufAppearancesDocument appDoc;
            require(AppearancesCodec::loadFromFile(client1525 / "assets" / *appFile, appDoc, err),
                    "Testy appearances load failed: " + err);
            const DatResult dat = ProtobufToDatConverter::convert(appDoc);
            require(dat.success, "Testy ProtobufToDatConverter failed");
            store.setItems(ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, dat));
        }

        const auto mapRes = OtbmReader::read(worldOtbm, store.getItemTypes().empty() ? nullptr : &store);
        require(mapRes.success && mapRes.map, "Testy 15.25 OtbmReader::read failed: " + mapRes.error);

        const auto zRes = ZonesXmlReader::read(client1525 / hdr.zone_file, *mapRes.map);
        require(zRes.success, "Testy 15.25 ZonesXmlReader failed: " + zRes.error);
        const auto mRes = SpawnXmlReader::read(client1525 / hdr.monster_file, *mapRes.map, SpawnKindFilter::MonstersOnly);
        require(mRes.success, "Testy 15.25 Monster SpawnXmlReader failed: " + mRes.error);
        const auto nRes = SpawnXmlReader::read(client1525 / hdr.npc_file, *mapRes.map, SpawnKindFilter::NpcsOnly);
        require(nRes.success, "Testy 15.25 NPC SpawnXmlReader failed: " + nRes.error);

        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "[Testy 15.25] world.otbm loaded in " << secs << "s"
                  << " tiles=" << mapRes.tile_count << " items=" << mapRes.item_count
                  << " zones=" << zRes.zones_loaded << " monsters=" << mRes.creatures_loaded
                  << " npcs=" << nRes.creatures_loaded << "\n";
    }

    const std::vector<const char*> legacyMaps = {
        "Tibia740/Tibia74.otbm",
        "Tibia800/realera.otbm",
        "Tibia860/realmap.otbm",
        "Tibia1098/1098.otbm"
    };
    for (const char* rel : legacyMaps) {
        const fs::path p = testyDir / rel;
        if (!fs::exists(p)) continue;
        const auto hdr = OtbmReader::readHeader(p);
        require(hdr.success, std::string("Testy legacy readHeader failed for ") + rel + ": " + hdr.error);
        std::cout << "[Testy legacy] " << rel << " otbm=v" << hdr.version.displayVersion()
                  << " size=" << hdr.version.width << "x" << hdr.version.height
                  << " compressed=" << (hdr.is_compressed ? "true" : "false") << "\n";
    }
}

} // namespace

#include "OtbmV5SpawnSchemaTests.h"

int main() {
    try {
        TempDirGuard tmp("tme-otbm-v5-gzip-tests");
        const ItemDefinitionStore store = makeStore();
        testOtbm5UncompressedAndGzip(tmp.path, store);
        testExtendedServerIdV4AndV5(tmp.path, store);
        testOtbmIdConverterGzipV5(tmp.path, store);
        testHistoryUndoRedoV5(store);
        testItemDefinitionResolverProtobuf();
        testOtbm5SpawnKindAndCreatureAlternatives(tmp.path);
        testConditionalTesty();
        std::cout << "OtbmV5GzipTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "OtbmV5GzipTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
