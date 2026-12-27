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
#include <stdexcept>
#include <string>
#include <toml++/toml.hpp>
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

#ifdef CLIENT_IO_STARTUP_TESTS_SOURCE_DIR
    const fs::path templatesPath = fs::path(CLIENT_IO_STARTUP_TESTS_SOURCE_DIR) / "clients_templates.toml";
    std::ifstream ifs(templatesPath, std::ios::binary);
    require(ifs.is_open(), "Failed to open clients_templates.toml");
    const toml::table doc = toml::parse(ifs, templatesPath.generic_string());
    const auto* clients = doc["clients"].as_array();
    require(clients != nullptr && !clients->empty(), "clients_templates.toml missing [[clients]] array");
    bool found855 = false;
    for (const auto& node : *clients) {
        const auto* entry = node.as_table();
        if (!entry) continue;
        if ((*entry)["name"].value_or(std::string{}) == "8.55" ||
            (*entry)["version"].value_or<int64_t>(0) == 855) {
            require((*entry)["datFormat"].value_or(std::string{}) == "86",
                    "clients_templates.toml 8.55 must specify datFormat = \"86\"");
            found855 = true;
            break;
        }
    }
    require(found855, "8.55 template missing from clients_templates.toml");

    const auto [versions, _] = ClientVersionPersistence::loadFromToml(templatesPath);
    auto it = versions.find(855u);
    require(it != versions.end() && it->second.getDatFormat() == DatFormat::Format86, "Loaded 8.55 must have Format86");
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
    auto mkType = [](uint32_t sid, uint32_t cid, const char* name, ItemGroup grp = ItemGroup::None) {
        ItemType it; it.server_id = sid; it.client_id = cid; it.group = grp; it.name = name; return it;
    };
    ItemDefinitionStore store;
    store.setItems({mkType(100, 70004, "ground", ItemGroup::Ground), mkType(300, 70002, "plain"),
                    mkType(400, 70003, "withAttr"), mkType(70000, 70001, "ext")});

    ChunkedMap map;
    map.createNew(256, 256, 1098, static_cast<uint32_t>(OtbmVersion::V4), 3, 57, "V4 ID test");
    map.setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V4,
        .use_attribute_map = true,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
    });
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
    require(ct != nullptr && !ct->hasGround() && ct->getItemCount() == 4,
            "Unknown ChildNode 70004 must remain in items_ (not promoted to ground)");
    const Item* c0 = ct->getItem(0);
    require(c0->getServerId() == 70004u && c0->isInvalidOtbmItem() &&
                c0->getInvalidOtbmData()->kind == InvalidOtbmItemKind::MissingItem &&
                c0->getInvalidOtbmData()->hasRawNode(),
            "Converted ChildNode 70004 must stay in items_[0] with preserved rawNode");
    require(ct->getItem(1)->getServerId() == 70002u, "300 -> 70002 without AttributeMap failed");
    require(ct->getItem(2)->getServerId() == 70003u && ct->getItem(2)->getActionId() == 555u,
            "400 -> 70003 with pre-existing AttributeMap failed");
    require(ct->getItem(3)->getServerId() == 70001u, "70000 -> 70001 failed");

    const auto toServer = OtbmIdConverter::convert(clientPath, backPath, ConversionDirection::ClientToServer, &store);
    require(toServer.success && toServer.items_converted == 4,
            "ClientToServer must convert all 4 items back");
    const auto readBack = OtbmReader::read(backPath);
    require(readBack.success && readBack.map != nullptr, "Read round-trip V4 failed");
    const Tile* bt = readBack.map->getTile(Position{100, 100, 7});
    require(bt && !bt->hasGround() && bt->getItemCount() == 4, "Round-trip tile item count mismatch");
    require(bt->getItem(0)->getServerId() == 100u, "70004 -> 100 failed");
    require(bt->getItem(1)->getServerId() == 300u, "70002 -> 300 failed");
    require(bt->getItem(2)->getServerId() == 400u && bt->getItem(2)->getActionId() == 555u,
            "70003 -> 400 failed");
    require(bt->getItem(3)->getServerId() == 70000u, "70001 -> 70000 failed");
}

void testOtbmOversizedStringGuards(const fs::path& dir) {
    ChunkedMap map;
    map.createNew(256, 256, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4, std::string(70000, 'D'));
    {
        auto profile = map.getFormatProfile();
        profile.use_attribute_map = false; // Native u16 OTBM_ATTR_DESC (7) path
        profile.zone_system_id = std::string(ZoneSystems::kCanary);
        map.setFormatProfile(profile);
    }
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
    require(t != nullptr &&
                (!readRes.map->getZoneStore() ||
                 !readRes.map->getZoneStore()->hasDataAt(Position{100, 100, 7})),
            "Malformed TileZone must not populate zone store");
    require(!readRes.warnings.empty(), "P1-12: Malformed TileZone must emit a warning");
    const auto* opaque = t->getOpaqueData();
    require(opaque == nullptr || opaque->opaqueChildNodes.empty(),
            "P1-12: Malformed TileZone must NOT be preserved in opaqueChildNodes");

    const fs::path rtPath = dir / "malformed_zone_rt.otbm";
    require(OtbmWriter::write(rtPath, *readRes.map, OtbmVersion::V5).success, "Round-trip write failed");
    const auto rtRes = OtbmReader::read(rtPath);
    require(rtRes.success && rtRes.map != nullptr, "Round-trip read failed");
    require(rtRes.warnings.empty(), "P1-12: Round-tripped map must not re-emit malformed TileZone");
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
    config.setConfigPath(dir / "startup_cfg.toml");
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
    io.AddMousePosEvent(160.0f, 152.0f);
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
    config.setConfigPath(dir / "cc_cfg.toml");
    ClientVersionRegistry registry;
    registry.setClientsFilePath(dir / "cc_clients.toml");

    ClientVersion c1(1, 860, "Client 1", 20);
    c1.setDefault(true);
    ClientVersion c2(2, 1098, "Client 2", 57);
    c2.setDefault(false);
    require(registry.addClient(c1) && registry.addClient(c2), "addClient failed");
    require(registry.getDefaultVersion() == 1u, "Initial default must be 1");

    ClientConfigurationController ctrl;
    ctrl.init(&registry, nullptr);
    ctrl.open();
    ClientConfig::IClientConfigEditorModel& model = ctrl;
    require(model.status().selected_index == 1u && model.formState().is_default,
            "Controller should open on default client 1");

    model.setDefaultClient(2u);
    require(model.status().default_index == 2u, "Draft default version should switch to 2");
    require(!model.getDraft(1u)->client.isDefault() && model.getDraft(2u)->client.isDefault(),
            "Draft ClientVersion::isDefault must reflect switch to 2");
    require(model.getDraft(1u)->is_dirty && model.getDraft(2u)->is_dirty,
            "setDefaultClient must mark both old and new default drafts dirty");
    require(registry.getDefaultVersion() == 1u,
            "Live registry default must remain untouched before saveAll()");
    require(!model.formState().is_default, "Active client 1 form is_default must update to false");

    model.discardChanges();
    require(model.status().default_index == 1u && registry.getDefaultVersion() == 1u,
            "discardChanges must restore default to 1");
    require(model.getDraft(1u)->client.isDefault() && !model.getDraft(2u)->client.isDefault(),
            "discardChanges must restore draft isDefault back to 1");
    require(!model.status().has_dirty, "discardChanges must clear dirty flags");
    require(model.formState().is_default, "discardChanges must refresh active client form is_default");

    model.selectClient(2u);
    model.setDefaultClient(2u);
    require(model.status().has_dirty && model.saveAll(), "saveAll failed: " + model.validationError());
    require(registry.getDefaultVersion() == 2u && !registry.getVersion(1u)->isDefault() &&
                registry.getVersion(2u)->isDefault(),
            "saveAll must commit default switch to live registry");
    require(!model.status().has_dirty, "saveAll must clear dirty flags");

    model.setDefaultClient(1u);
    model.discardChanges();
    require(model.status().default_index == 2u && registry.getDefaultVersion() == 2u &&
                !model.getDraft(1u)->client.isDefault() && model.getDraft(2u)->client.isDefault(),
            "discardChanges after committed saveAll must cleanly restore to saved default 2");
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-client-io-startup-tests");
        testDat855AndTemplates();
        testOtbInvalidRootAndZeroItems(tmp.path);
        testOtbmIdConverterExtendedV4(tmp.path);
        testOtbmOversizedStringGuards(tmp.path);
        testMalformedTileZonePreserved(tmp.path);
        testForceUseFromDatFlag();
        testProtobufCatalogPathAndValidation(tmp.path);
        testStartupNullClientCannotForceLoad(tmp.path);
        testClientConfigDefaultDiscardAndSync(tmp.path);
        std::cout << "ClientIoAndStartupTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ClientIoAndStartupTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
