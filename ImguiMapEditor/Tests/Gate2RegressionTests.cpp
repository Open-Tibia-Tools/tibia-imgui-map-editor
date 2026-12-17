#include "Application/AppStateManager.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Controllers/StartupController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Tile.h"
#include "IO/NodeFileWriter.h"
#include "IO/OtbReader.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Readers/DatReaderFactory.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/OtbmSettings.h"
#include "Services/RecentLocationsService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/DTOs/RecentMapEntry.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using MapEditor::AppStateManager;
using MapEditor::AppLogic::MapOperationHandler;
using MapEditor::AppLogic::MapTabManager;
using MapEditor::AppLogic::StartupController;
using MapEditor::Brushes::BrushRegistry;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::UI;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* name) : path(fs::temp_directory_path() / name) {
        std::error_code ec; fs::remove_all(path, ec); fs::create_directories(path);
    }
    ~TempDirGuard() { std::error_code ec; fs::remove_all(path, ec); }
};

void writeBytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to create file: " + p.string());
    if (!bytes.empty()) f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    require(f.good(), "Failed to write file: " + p.string());
}

void writeText(const fs::path& p, const std::string& text) {
    writeBytes(p, std::vector<uint8_t>(text.begin(), text.end()));
}

struct OtbBuilder {
    std::vector<uint8_t> out;
    void writeHeader() { out.insert(out.end(), {'O', 'T', 'B', 'I'}); }
    void beginNode(uint8_t type) { out.push_back(0xFEu); out.push_back(type); }
    void endNode() { out.push_back(0xFFu); }
    void writeEsc(uint8_t b) { if (b == 0xFDu || b == 0xFEu || b == 0xFFu) out.push_back(0xFDu); out.push_back(b); }
    void writeEscBytes(const uint8_t* ptr, size_t len) { for (size_t i = 0; i < len; ++i) writeEsc(ptr[i]); }
    void writeU16(uint16_t v) { const uint8_t b[2]{static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu)}; writeEscBytes(b, 2); }
    void writeU32(uint32_t v) {
        const uint8_t b[4]{static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu),
                           static_cast<uint8_t>((v >> 16u) & 0xFFu), static_cast<uint8_t>((v >> 24u) & 0xFFu)};
        writeEscBytes(b, 4);
    }
    void writeAttrU16(uint8_t attr, uint16_t v) { writeEsc(attr); writeU16(2u); writeU16(v); }
    void writeToFile(const fs::path& p) const { writeBytes(p, out); }
};

void testDat855AndTemplates() {
    auto reader = DatReaderFactory::create(855);
    require(reader != nullptr, "DatReaderFactory::create(855) returned null");
    require(dynamic_cast<DatReaderV860*>(reader.get()) != nullptr,
            "DatReaderFactory::create(855) must return DatReaderV860 (Gen5)");
    require(!reader->usesExtendedSprites(), "8.55 must not use extended sprites");

#ifdef GATE2_TESTS_SOURCE_DIR
    const fs::path templatesPath = fs::path(GATE2_TESTS_SOURCE_DIR) / "clients_templates.json";
    std::ifstream ifs(templatesPath);
    require(ifs.is_open(), "Failed to open clients_templates.json");
    const nlohmann::json j = nlohmann::json::parse(ifs);
    bool found855 = false;
    for (const auto& entry : j.at("clients")) {
        if (entry.value("name", "") == "8.55" || entry.value("version", 0u) == 855u) {
            require(entry.contains("datFormat") && entry.at("datFormat").get<int>() == 5,
                    "clients_templates.json 8.55 must specify datFormat: 5");
            found855 = true;
            break;
        }
    }
    require(found855, "8.55 template missing from clients_templates.json");

    const auto [versions, _] = ClientVersionPersistence::loadFromJson(templatesPath);
    auto it = versions.find(855u);
    require(it != versions.end() && static_cast<int>(it->second.getDatFormat()) == 5,
            "Loaded 8.55 ClientVersion must have datFormat == 5");
#endif
}

void testOtbInvalidRootAndZeroItems(const fs::path& dir) {
    {
        OtbBuilder b;
        b.writeHeader(); b.beginNode(0x00u); b.writeU32(0u);
        b.writeEsc(0x99u); b.writeU16(4u); b.writeU32(0u); // Invalid root attr (expected 0x01)
        b.beginNode(1u); b.writeU32(0u);
        b.writeAttrU16(0x10u, 100u); b.writeAttrU16(0x11u, 200u);
        b.endNode(); b.endNode();
        const fs::path p = dir / "invalid_root.otb";
        b.writeToFile(p);
        require(!OtbReader::read(p).success, "OtbReader::read must fail on invalid root version attribute 0x99");
    }
    {
        OtbBuilder b;
        b.writeHeader(); b.beginNode(0x00u); b.writeU32(0u);
        b.writeEsc(0x01u); b.writeU16(140u);
        b.writeU32(3u); b.writeU32(57u); b.writeU32(1u);
        std::array<uint8_t, 128> csd{};
        b.writeEscBytes(csd.data(), csd.size());
        b.endNode();
        const fs::path p = dir / "zero_items.otb";
        b.writeToFile(p);
        require(!OtbReader::read(p).success, "OtbReader::read must fail on 0-item OTB files");
    }
}

void testOtbmIdConverterExtendedV4(const fs::path& dir) {
    auto mkType = [](uint32_t sid, uint32_t cid, const char* name) {
        ItemType it; it.server_id = sid; it.client_id = cid; it.name = name; return it;
    };
    ItemDefinitionStore store;
    store.setItems({mkType(100, 70004, "ground"), mkType(300, 70002, "plain"),
                    mkType(400, 70003, "withAttr"), mkType(70000, 70001, "ext")});

    ChunkedMap map;
    map.createNew(256, 256, 1098, static_cast<uint32_t>(OtbmVersion::V4), 3, 57, "V4 ID test");
    Tile* t = map.getOrCreateTile(Position{100, 100, 7});
    t->setGround(std::make_unique<Item>(100));          // inline tile item (<=65535 -> >65535)
    t->addItemDirect(std::make_unique<Item>(300));    // no AttributeMap (<=65535 -> >65535)
    auto itemWithAttr = std::make_unique<Item>(400);  // has AttributeMap (<=65535 -> >65535)
    itemWithAttr->setActionId(555);
    t->addItemDirect(std::move(itemWithAttr));
    t->addItemDirect(std::make_unique<Item>(70000));  // >65535 -> >65535 (70000 -> 70001)

    const fs::path inPath = dir / "v4_in.otbm";
    const fs::path clientPath = dir / "v4_client.otbm";
    const fs::path backPath = dir / "v4_back.otbm";
    require(OtbmWriter::write(inPath, map, OtbmVersion::V4).success, "V4 write failed");

    const auto toClient = OtbmIdConverter::convert(inPath, clientPath, ConversionDirection::ServerToClient, &store);
    require(toClient.success && toClient.items_converted == 4,
            "ServerToClient must convert all 4 items");

    const auto readClient = OtbmReader::read(clientPath);
    require(readClient.success && readClient.map != nullptr, "Read converted V4 failed");
    const Tile* ct = readClient.map->getTile(Position{100, 100, 7});
    require(ct != nullptr && ct->getGround() != nullptr, "Converted tile/ground missing");
    require(ct->getGround()->getServerId() == 70004u,
            "Inline tile item 100 -> 70004 failed: got " + std::to_string(ct->getGround()->getServerId()));
    require(ct->getItemCount() == 3, "Expected 3 non-ground items after conversion");
    require(ct->getItem(0)->getServerId() == 70002u, "300 -> 70002 without AttributeMap failed");
    require(ct->getItem(1)->getServerId() == 70003u && ct->getItem(1)->getActionId() == 555u,
            "400 -> 70003 with pre-existing AttributeMap failed");
    require(ct->getItem(2)->getServerId() == 70001u, "70000 -> 70001 failed");

    const auto toServer = OtbmIdConverter::convert(clientPath, backPath, ConversionDirection::ClientToServer, &store);
    require(toServer.success && toServer.items_converted == 4,
            "ClientToServer must convert all 4 items back");
    const auto readBack = OtbmReader::read(backPath);
    require(readBack.success && readBack.map != nullptr, "Read round-trip V4 failed");
    const Tile* bt = readBack.map->getTile(Position{100, 100, 7});
    require(bt && bt->getGround() && bt->getGround()->getServerId() == 100u, "70004 -> 100 failed");
    require(bt->getItem(0)->getServerId() == 300u, "70002 -> 300 failed");
    require(bt->getItem(1)->getServerId() == 400u && bt->getItem(1)->getActionId() == 555u,
            "70003 -> 400 failed");
    require(bt->getItem(2)->getServerId() == 70000u, "70001 -> 70000 failed");
}

void testOtbmOversizedStringGuards(const fs::path& dir) {
    ChunkedMap map;
    map.createNew(256, 256, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4, std::string(70000, 'D'));
    map.setSpawnFile("s-mon.xml");
    map.setNpcFile("s-npc.xml");
    map.setHouseFile("s-house.xml");
    map.setZoneFile("s-zones.xml");

    Tile* t = map.getOrCreateTile(Position{100, 100, 7});
    t->setGround(std::make_unique<Item>(100));
    auto item = std::make_unique<Item>(200);
    item->setActionId(123);
    item->setText(std::string(70000, 'T'));
    item->setDescription(std::string(70000, 'B'));
    item->setCharges(456);
    t->addItem(std::move(item));

    const fs::path p = dir / "oversized_strings.otbm";
    require(OtbmWriter::write(p, map, OtbmVersion::V5).success, "Write oversized strings failed");

    const auto hdr = OtbmReader::readHeader(p);
    require(hdr.success, "readHeader failed after oversized description: " + hdr.error);
    require(hdr.version.description.empty(), "Oversized MapData description must be omitted");
    require(hdr.spawn_file == "s-mon.xml" && hdr.npc_file == "s-npc.xml" &&
                hdr.house_file == "s-house.xml" && hdr.zone_file == "s-zones.xml",
            "Oversized MapData description corrupted subsequent sidecar attributes");

    const auto readRes = OtbmReader::read(p);
    require(readRes.success && readRes.map != nullptr, "OtbmReader::read failed: " + readRes.error);
    const Tile* lt = readRes.map->getTile(Position{100, 100, 7});
    require(lt != nullptr && lt->getItemCount() == 1, "Tile/item missing after oversized string write");
    const Item* li = lt->getItem(0);
    require(li->getActionId() == 123u && li->getCharges() == 456u,
            "Oversized item text/desc corrupted subsequent item attributes");
    require(li->getText().empty() && li->getDescription().empty(),
            "Oversized item text/desc must be omitted");
}

void testMalformedTileZonePreserved(const fs::path& dir) {
    const fs::path rawPath = dir / "malformed_zone.otbm";
    {
        NodeFileWriteHandle w(rawPath, "OTBM");
        require(w.isOk(), "Failed to open NodeFileWriteHandle");
        w.startNode(0);
        w.writeU32(static_cast<uint32_t>(OtbmVersion::V5));
        w.writeU16(256); w.writeU16(256); w.writeU32(0); w.writeU32(0);
        w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
        w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
        w.writeU16(100); w.writeU16(100); w.writeU8(7);
        w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
        w.writeU8(0); w.writeU8(0);
        w.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
        w.writeU16(2); w.writeU16(42); // Claims 2 zone IDs, supplies 1 (4 bytes != 6)
        w.endNode(); w.endNode(); w.endNode(); w.endNode(); w.endNode();
        w.close();
        require(w.isOk(), "NodeFileWriteHandle close failed");
    }

    const auto readRes = OtbmReader::read(rawPath);
    require(readRes.success && readRes.map != nullptr, "Failed to read malformed TileZone map");
    const Tile* t = readRes.map->getTile(Position{100, 100, 7});
    require(t != nullptr && t->getZoneIds().empty(), "Malformed TileZone must not populate zoneIds");
    const auto* opaque = t->getOpaqueData();
    require(opaque != nullptr && opaque->opaqueChildNodes.size() == 1,
            "Malformed TileZone must be preserved in opaqueChildNodes");
    require(opaque->opaqueChildNodes[0].nodeType == static_cast<uint8_t>(OtbmNode::TileZone) &&
                opaque->opaqueChildNodes[0].rawBytes.size() == 4,
            "Preserved TileZone payload mismatch");

    const fs::path rtPath = dir / "malformed_zone_rt.otbm";
    require(OtbmWriter::write(rtPath, *readRes.map, OtbmVersion::V5).success, "Round-trip write failed");
    const auto rtRes = OtbmReader::read(rtPath);
    require(rtRes.success && rtRes.map != nullptr, "Round-trip read failed");
    const Tile* rtt = rtRes.map->getTile(Position{100, 100, 7});
    require(rtt != nullptr && rtt->getOpaqueData() != nullptr &&
                rtt->getOpaqueData()->opaqueChildNodes.size() == 1,
            "Malformed TileZone lost on round-trip");
    require(rtt->getOpaqueData()->opaqueChildNodes[0].rawBytes == opaque->opaqueChildNodes[0].rawBytes,
            "Malformed TileZone bytes altered on round-trip");
}

void testForceUseFromDatFlag() {
    DatResult dr;
    dr.success = true;
    ClientItem forceItem;
    forceItem.id = 100;
    forceItem.force_use = true;
    forceItem.usable = false;
    ClientItem usableItem;
    usableItem.id = 101;
    usableItem.force_use = false;
    usableItem.usable = true;
    dr.items = {forceItem, usableItem};

    const auto items = ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, dr);
    require(items.size() == 2, "Expected 2 resolved items");
    require(hasFlag(items[0].flags, ItemFlag::ForceUse) && !hasFlag(items[0].flags, ItemFlag::Useable),
            "force_use=true, usable=false must set ForceUse and not Useable");
    require(!hasFlag(items[1].flags, ItemFlag::ForceUse) && hasFlag(items[1].flags, ItemFlag::Useable),
            "force_use=false, usable=true must set Useable and not ForceUse");
}

void testProtobufCatalogPathAndValidation(const fs::path& dir) {
    const fs::path protoDir = dir / "proto_client";
    const fs::path assets = protoDir / "assets";
    writeBytes(assets / "appearances-1234.dat", {0x08, 0x01});
    writeText(assets / "catalog-content.json", R"([{"type":"appearances","file":"appearances-1234.dat"}])");

    ClientVersion cv(1, 1525, "15.25", 4);
    cv.setDataSource(ItemDataSource::Protobuf);
    cv.setClientPath(protoDir);
    cv.setMetadataFile("assets/appearances-1234.dat");
    cv.setSpritesFile("assets/catalog-content.json");

    const fs::path cat = cv.getCatalogPath();
    require(cat.filename() == "catalog-content.json" && cat.extension() == ".json",
            "getCatalogPath must resolve to catalog-content.json, got: " + cat.string());
    require(cv.validateFiles(), "validateFiles should pass when catalog-content.json & appearances exist");

    cv.setSpritesFile("");
    const fs::path catNoSprites = cv.getCatalogPath();
    require(catNoSprites.filename() == "catalog-content.json" && cv.validateFiles(),
            "getCatalogPath/validateFiles should resolve sibling catalog-content.json");

    std::error_code ec;
    fs::remove(assets / "catalog-content.json", ec);
    require(!cv.validateFiles(), "validateFiles must return false when catalog-content.json is missing (spritesFile empty)");
    cv.setSpritesFile("assets/catalog-content.json");
    require(!cv.validateFiles(), "validateFiles must return false when catalog-content.json is missing");
}

void testStartupNullClientCannotForceLoad(const fs::path& dir) {
    ChunkedMap map;
    map.createNew(256, 256, 9999, static_cast<uint32_t>(OtbmVersion::V5), 99, 99, "Unmatched");
    const fs::path mapPath = dir / "unmatched.otbm";
    require(OtbmWriter::write(mapPath, map, OtbmVersion::V5).success, "Write unmatched map failed");

    ConfigService config;
    config.setConfigPath(dir / "startup_cfg.json");
    ClientVersionRegistry registry;
    RecentLocationsService recent;
    ViewSettings viewSettings;
    MapTabManager tabManager;
    BrushRegistry brushRegistry;
    TilesetService tilesetService(brushRegistry);
    OtbmSettings otbmSettings;
    AppStateManager stateManager;
    MapOperationHandler mapOps(config, registry, recent, viewSettings, tabManager,
                               brushRegistry, tilesetService, otbmSettings);

    StartupDialog dialog;
    dialog.initialize(&registry, &config);
    StartupController startup(dialog, mapOps, config, registry, recent, stateManager);

    const std::vector<RecentMapEntry> entries{
        {mapPath, "unmatched.otbm", "2026-12-17 12:00", 0, true},
    };

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int texW = 0, texH = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &texW, &texH);

    auto runFrame = [&]() {
        ImGui::NewFrame();
        dialog.render(entries, startup.getMatchedClientIndex());
        ImGui::Render();
    };
    runFrame();
    io.AddMousePosEvent(320.0f, 160.0f);
    io.AddMouseButtonEvent(0, true);
    runFrame();
    io.AddMouseButtonEvent(0, false);
    runFrame();

    require(dialog.hasResult(), "Expected SelectRecentMap result from StartupDialog click");
    // Pre-arm mismatch/ignore_signatures to verify evaluateClientCompatibility(nullptr) clears them
    dialog.setSignatureMismatch(true, "stale");
    dialog.setIgnoreSignatures(true);
    startup.update();

    require(startup.getMatchedClientIndex() == 0u, "Matched client index must be 0");
    require(!dialog.isIgnoreSignatures(),
            "evaluateClientCompatibility(nullptr) must set signature_mismatch=false (clearing ignore_signatures)");
    require(!dialog.canLoadNow(), "canLoadNow must be false when client == nullptr");

    dialog.setIgnoreSignatures(true);
    require(!dialog.canLoadNow(),
            "canLoadNow must remain false when client == nullptr even if ignore_signatures is set");

    ImGui::DestroyContext(ctx);
}

void testClientConfigDefaultDiscardAndSync(const fs::path& dir) {
    ConfigService config;
    config.setConfigPath(dir / "cc_cfg.json");
    ClientVersionRegistry registry;
    registry.setConfigPath(dir / "cc_clients.json");

    ClientVersion c1(1, 860, "Client 1", 20);
    c1.setDefault(true);
    ClientVersion c2(2, 1098, "Client 2", 57);
    c2.setDefault(false);
    require(registry.addClient(c1) && registry.addClient(c2), "addClient failed");
    require(registry.getDefaultVersion() == 1u, "Initial default must be 1");

    ClientConfigurationController ctrl;
    ctrl.open(registry, config);
    require(ctrl.activeVersion() == 1u && ctrl.getBuffers().isDefault,
            "Controller should open on default client 1");

    ctrl.setDefaultClient(2u);
    require(registry.getDefaultVersion() == 2u, "Default version should switch to 2");
    require(!registry.getVersion(1u)->isDefault() && registry.getVersion(2u)->isDefault(),
            "ClientVersion::isDefault must reflect switch to 2");
    require(registry.getVersion(1u)->isDirty() && registry.getVersion(2u)->isDirty(),
            "setDefaultClient must mark both old and new defaults dirty");
    require(!ctrl.getBuffers().isDefault, "Active client 1 buffer isDefault must update to false");

    ctrl.discardChanges();
    require(registry.getDefaultVersion() == 1u, "discardChanges must restore registry default to 1");
    require(registry.getVersion(1u)->isDefault() && !registry.getVersion(2u)->isDefault(),
            "discardChanges must restore ClientVersion::isDefault back to 1");
    require(!ctrl.hasDirty(), "discardChanges must clear dirty flags");
    require(ctrl.getBuffers().isDefault, "discardChanges must refresh active client buffer isDefault");

    ctrl.selectClient(2u);
    auto ed = ctrl.getEditableBuffers();
    *ed.isDefault = true;
    ctrl.syncToClient(*registry.getVersion(2u));
    require(registry.getDefaultVersion() == 2u && registry.getVersion(1u)->isDirty(),
            "syncToClient enabling default must dirty prior default 1 and set default to 2");

    ctrl.discardChanges();
    require(registry.getDefaultVersion() == 1u && registry.getVersion(1u)->isDefault() &&
                !registry.getVersion(2u)->isDefault(),
            "discardChanges after syncToClient must cleanly restore default back to 1");
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-gate2-regression-tests");
        testDat855AndTemplates();
        testOtbInvalidRootAndZeroItems(tmp.path);
        testOtbmIdConverterExtendedV4(tmp.path);
        testOtbmOversizedStringGuards(tmp.path);
        testMalformedTileZonePreserved(tmp.path);
        testForceUseFromDatFlag();
        testProtobufCatalogPathAndValidation(tmp.path);
        testStartupNullClientCannotForceLoad(tmp.path);
        testClientConfigDefaultDiscardAndSync(tmp.path);
        std::cout << "Gate2RegressionTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Gate2RegressionTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
