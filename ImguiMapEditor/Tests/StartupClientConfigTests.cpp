#include "Application/MapCompatibilityCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Controllers/StartupController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/Dialogs/StartupDashboardService.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/TilesetService.h"
#include "UI/DTOs/RecentMapEntry.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/Startup/AvailableClientsPanel.h"
#include "UI/Dialogs/Startup/RecentMapsPanel.h"
#include "UI/Dialogs/Startup/SelectedMapPanel.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Panels/NewMapPanel.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using MapEditor::AppLogic::StartupController;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::ClientConfig;
using namespace MapEditor::UI;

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

void writeBytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    require(f.is_open(), "Failed to create file: " + p.string());
    if (!bytes.empty()) {
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    require(f.good(), "Failed to write file: " + p.string());
}

void writeText(const fs::path& p, const std::string& text) {
    writeBytes(p, std::vector<uint8_t>(text.begin(), text.end()));
}

void writeRawOtbmHeader(const fs::path& p, uint32_t raw_version,
                        uint32_t items_major, uint32_t items_minor,
                        std::string_view spawn_file,
                        std::string_view house_file) {
    std::vector<uint8_t> bytes{'O', 'T', 'B', 'M'};
    auto pushU8 = [&](uint8_t v) { bytes.push_back(v); };
    auto pushU16 = [&](uint16_t v) {
        bytes.push_back(static_cast<uint8_t>(v & 0xFFu));
        bytes.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    };
    auto pushU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    };
    auto pushStrAttr = [&](uint8_t attr, std::string_view s) {
        pushU8(attr);
        pushU16(static_cast<uint16_t>(s.size()));
        for (unsigned char c : s) {
            bytes.push_back(static_cast<uint8_t>(c));
        }
    };

    pushU8(0xFE);
    pushU8(static_cast<uint8_t>(OtbmNode::RootHeader));
    pushU32(raw_version);
    pushU16(256u);
    pushU16(256u);
    pushU32(items_major);
    pushU32(items_minor);

    pushU8(0xFE);
    pushU8(static_cast<uint8_t>(OtbmNode::MapData));
    pushStrAttr(static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile), spawn_file);
    pushStrAttr(static_cast<uint8_t>(OtbmAttribute::ExtHouseFile), house_file);
    pushU8(0xFF);
    pushU8(0xFF);
    writeBytes(p, bytes);
}

struct PbEncoder {
    std::vector<uint8_t> buf;
    void varint(uint64_t v) {
        while (v >= 0x80u) {
            buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
            v >>= 7u;
        }
        buf.push_back(static_cast<uint8_t>(v));
    }
    void tagVarint(uint32_t field, uint64_t v) {
        varint((static_cast<uint64_t>(field) << 3u) | 0u);
        varint(v);
    }
    void tagBytes(uint32_t field, const std::vector<uint8_t>& bytes) {
        varint((static_cast<uint64_t>(field) << 3u) | 2u);
        varint(bytes.size());
        buf.insert(buf.end(), bytes.begin(), bytes.end());
    }
    void tagString(uint32_t field, const std::string& s) {
        varint((static_cast<uint64_t>(field) << 3u) | 2u);
        varint(s.size());
        buf.insert(buf.end(), s.begin(), s.end());
    }
};

void buildSyntheticProtobufFolder(const fs::path& root) {
    const fs::path assets = root / "assets";
    writeText(assets / "catalog-content.json", R"([
        {"type":"appearances","file":"appearances-1525.dat"},
        {"type":"sprite","file":"sheet0.bmp.lzma","spritetype":0,"firstspriteid":1,"lastspriteid":144,"area":1}
    ])");
    writeBytes(assets / "sheet0.bmp.lzma", {0x00, 0x70, 0x0A, 0xFA, 0x80, 0x24});

    PbEncoder si, fg, bank, flags, obj, rootPb;
    si.tagVarint(1, 1);
    si.tagVarint(2, 1);
    si.tagVarint(3, 1);
    si.tagVarint(4, 1);
    si.tagVarint(5, 1);
    fg.tagVarint(1, 2);
    fg.tagBytes(3, si.buf);
    bank.tagVarint(1, 120);
    flags.tagBytes(1, bank.buf);
    obj.tagVarint(1, 100);
    obj.tagBytes(2, fg.buf);
    obj.tagBytes(3, flags.buf);
    obj.tagString(4, "proto grass");
    rootPb.tagBytes(1, obj.buf);
    writeBytes(assets / "appearances-1525.dat", rootPb.buf);
}

void testClientConfigurationControllerAndSync(const fs::path& tmp) {
    const fs::path cfgDir = tmp / "cc_test";
    const fs::path protoDir = cfgDir / "tibia1525";
    buildSyntheticProtobufFolder(protoDir);

    ConfigService config;
    config.setConfigPath(cfgDir / "config.toml");

    ClientVersionRegistry registry;
    registry.setClientsFilePath(cfgDir / "clients_saved.toml");

    ClientVersion cv1(1, 1098, "10.98", 57);
    cv1.setDataSource(ItemDataSource::OTB);
    cv1.setMapVersionsSupported({1, 2, 3});
    cv1.setDefault(true);

    ClientVersion cv2(2, 1525, "15.25 Proto", 4);
    cv2.setDataSource(ItemDataSource::Protobuf);
    cv2.setDatFormat(DatFormat::Format1057);
    cv2.setMapVersionsSupported({0, 1, 2, 3, 4});
    cv2.setClientPath(protoDir);
    cv2.setMetadataFile("assets/catalog-content.json");
    cv2.setSpritesFile("assets/catalog-content.json");

    require(registry.addClient(cv1) && registry.addClient(cv2), "addClient failed");
    require(registry.getDefaultVersion() == 1, "Initial default version should be 1");
    registry.setDefaultVersion(2);
    require(registry.getDefaultVersion() == 2 && !registry.getVersion(1)->isDefault() &&
                registry.getVersion(2)->isDefault(),
            "setDefaultVersion should preserve single-default invariant");

    int changeCount = 0;
    ClientConfigurationController ctrl;
    ctrl.init(&registry, [&]() { ++changeCount; });
    ctrl.open();
    IClientConfigEditorModel& model = ctrl;
    require(model.status().is_open && model.status().selected_index == 2u,
            "Controller should open with default client 2 selected");

    // PROTO and OTBM 0..4 isolated draft round-trip
    const auto* d2 = model.getSelectedDraft();
    const auto& form = model.formState();
    require(d2 != nullptr && d2->client.getDataSource() == ItemDataSource::Protobuf && form.is_default,
            "Selected draft must preserve Protobuf and is_default=true");
    for (size_t i = 0; i < form.otbm_flags.size(); ++i) {
        require(form.otbm_flags[i], "Selected form OTBM 0..4 flags mismatch");
    }

    model.setOtbmFlag(1, false);
    model.setOtbmFlag(3, false);
    model.setDataSource(ItemDataSource::Protobuf);
    model.setDefaultClient(0);
    require(model.getDraft(2)->client.getDataSource() == ItemDataSource::Protobuf &&
                model.getDraft(2)->client.getMapVersionsSupported() == std::vector<uint32_t>({0, 2, 4}),
            "Draft must keep Protobuf and OTBM 0, 2, 4");
    require(model.status().default_index == 0u && !model.getDraft(2)->client.isDefault() &&
                registry.getDefaultVersion() == 2 && registry.getVersion(2)->isDefault(),
            "Draft default clear must not mutate live registry before saveAll()");
    model.setDefaultClient(2);
    require(model.status().default_index == 2u && model.getDraft(2)->client.isDefault(),
            "Re-enabling default failed");

    // Setting external items.otb must preserve clientPath (C3 fix)
    model.selectClient(1);
    model.setTextField(ClientConfigTextField::ClientPath, formatNativePath(protoDir), true);
    const fs::path extOtb = cfgDir / "external" / "items.otb";
    model.setTextField(ClientConfigTextField::ItemsDbPath, formatNativePath(extOtb), true);
    require(model.getSelectedDraft()->client.getClientPath() == protoDir &&
                model.getSelectedDraft()->client.getCustomItemsDbPath() == extOtb,
            "Setting external itemsDb must preserve clientPath and store custom path");

    // Async folder detection on synthetic Protobuf folder
    model.applyClientFolderAndDetect(protoDir);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (model.status().isDetectingClient(1) && std::chrono::steady_clock::now() < deadline) {
        ctrl.processAsync();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ctrl.processAsync();
    require(!model.status().isDetectingClient(1), "Async detection timed out");

    const auto* d1 = model.getDraft(1);
    require(d1->client.getDataSource() == ItemDataSource::Protobuf &&
                d1->client.getMetadataFile() == "assets/appearances-1525.dat" &&
                d1->client.getSpritesFile() == "assets/catalog-content.json" &&
                d1->client.getCustomItemsDbPath().empty() &&
                d1->readiness.status == ClientReadinessStatus::Ready,
            "Async Protobuf detection draft fields/readiness mismatch");

    require(model.saveAll(), "saveAll() failed: " + model.validationError());
    require(changeCount == 1 && fs::exists(cfgDir / "clients_saved.toml") &&
                registry.getVersion(1)->getDataSource() == ItemDataSource::Protobuf,
            "saveAll() must write clients_saved.toml, emit on_change_, and commit to registry");
    model.close();
    require(!model.status().is_open, "close() must mark controller closed");
}

void testNewMapPanel(const fs::path& tmp) {
    ClientTemplate tpl1525;
    tpl1525.version = 1525;
    tpl1525.name = "15.25";
    tpl1525.data_source = ItemDataSource::Protobuf;
    tpl1525.otb_id = 4;
    tpl1525.otb_major = 4;
    tpl1525.otbm_versions = {4};

    NewMapPanel::State state;
    NewMapPanel::applyTemplate(state, 42, tpl1525);
    require(state.selected_template_index == 42, "applyTemplate index mismatch");
    require(state.otbm_version == 4u, "applyTemplate 15.25 must set raw otbm_version=4 (OTBM 5)");
    require(state.items_major == 4u && state.items_minor == 4u, "applyTemplate items version mismatch");
    require(state.format_profile.server_family == ServerFamily::Canary &&
                !state.format_profile.compress_gzip &&
                state.format_profile.usesSplitSpawns() &&
                state.format_profile.zone_system_id == ZoneSystems::kCanary &&
                state.format_profile.fluid_mapping == FluidMapping::Canary,
            "applyTemplate 15.25 must populate full Canary MapFormatProfile");

    ClientVersion cv1525(7, 1525, "15.25", 4);
    cv1525.setDataSource(ItemDataSource::Protobuf);
    cv1525.setOtbMajor(4);
    cv1525.setMapVersionsSupported({4});
    NewMapPanel::State cvState;
    NewMapPanel::applyClientVersion(cvState, cv1525);
    require(cvState.format_profile == state.format_profile &&
                cvState.otbm_version == state.otbm_version &&
                cvState.items_major == state.items_major &&
                cvState.items_minor == state.items_minor,
            "applyClientVersion and applyTemplate must resolve identical MapFormatProfile");

    NewMapPanel::applyServerFamily(cvState, ServerFamily::Tfs, &cv1525, nullptr);
    require(cvState.format_profile.server_family == ServerFamily::Tfs &&
                !cvState.format_profile.compress_gzip &&
                !cvState.format_profile.usesSplitSpawns() &&
                cvState.format_profile.zone_system_id.empty() &&
                cvState.format_profile.fluid_mapping == FluidMapping::Tfs &&
                cvState.items_major == 3u && cvState.items_minor == 57u,
            "applyServerFamily(Tfs) must switch profile & items defaults cleanly");

#ifdef STARTUP_CONFIG_TESTS_SOURCE_DIR
    const auto templates = ClientVersionPersistence::loadTemplatesFromToml(
        fs::path(STARTUP_CONFIG_TESTS_SOURCE_DIR) / "clients_templates.toml");
    const auto it = std::find_if(templates.begin(), templates.end(),
                                 [](const ClientTemplate& t) { return t.version == 1525; });
    require(it != templates.end(), "15.25 template missing from clients_templates.toml");
    require(it->data_source == ItemDataSource::Protobuf, "15.25 TOML template must be Protobuf");
    NewMapPanel::State tomlState;
    NewMapPanel::applyTemplate(tomlState, static_cast<int>(it - templates.begin()), *it);
    require(tomlState.otbm_version == 4u, "15.25 TOML template must select OTBM raw 4 (OTBM 5)");
#endif
    (void)tmp;
}

void testRecentMapsPanel(const fs::path& tmp) {
    const fs::path existingA = tmp / "maps" / "very_long_subdirectory_name_for_testing" / "alpha.otbm";
    const fs::path existingB = tmp / "maps" / "beta_world.otbm";
    const fs::path missingC = tmp / "maps" / "ghost_missing.otbm";
    writeText(existingA, "x");
    writeText(existingB, "y");

    std::vector<RecentMapEntry> entries{
        {existingA, "alpha.otbm", "2026-12-17 10:00", 1098, fs::exists(existingA)},
        {existingB, "beta_world.otbm", "2026-12-17 11:00", 1525, fs::exists(existingB)},
        {missingC, "ghost_missing.otbm", "File not found", 0, fs::exists(missingC)},
    };

    require(RecentMapsPanel::countMissing(entries) == 1u, "countMissing should return 1");
    require(RecentMapsPanel::matchesFilter(entries[0], ""), "Empty filter must match");
    require(RecentMapsPanel::matchesFilter(entries[0], "ALPHA"), "Case-insensitive filename filter failed");
    require(RecentMapsPanel::matchesFilter(entries[0], "very_long_subdirectory"), "Path filter failed");
    require(!RecentMapsPanel::matchesFilter(entries[0], "beta"), "Non-matching filter should return false");

    const auto filtered = RecentMapsPanel::filterIndices(entries, "world");
    require(filtered.size() == 1u && filtered[0] == 1u, "filterIndices mismatch");

    const std::string subA = RecentMapsPanel::formatParentSubtitle(entries[0]);
    require(subA.find(".../very_long_subdirectory_name_for_testing") != std::string::npos &&
                subA.find("2026-12-17 10:00") != std::string::npos,
            "formatParentSubtitle existing/truncated mismatch: " + subA);

    const std::string subMissing = RecentMapsPanel::formatParentSubtitle(entries[2]);
    require(subMissing.find("| Missing") != std::string::npos,
            "formatParentSubtitle missing badge mismatch: " + subMissing);
}

void testAvailableClientsPanel(const fs::path& tmp) {
    require(std::string(AvailableClientsPanel::dataSourceBadge(ItemDataSource::OTB)) == "OTB", "OTB badge");
    require(std::string(AvailableClientsPanel::dataSourceBadge(ItemDataSource::SRV)) == "SRV", "SRV badge");
    require(std::string(AvailableClientsPanel::dataSourceBadge(ItemDataSource::DAT)) == "DAT", "DAT badge");
    require(std::string(AvailableClientsPanel::dataSourceBadge(ItemDataSource::Protobuf)) == "PROTO",
            "Protobuf badge must be PROTO");

    const fs::path protoDir = tmp / "avail_proto";
    buildSyntheticProtobufFolder(protoDir);

    ClientVersion protoClient(10, 1525, "Tibia 15.25", 4);
    protoClient.setDataSource(ItemDataSource::Protobuf);
    protoClient.setOtbMajor(4);
    protoClient.setClientPath(protoDir);
    protoClient.setMetadataFile("assets/catalog-content.json");
    protoClient.setSpritesFile("assets/catalog-content.json");
    protoClient.setDefault(true);

    ClientVersion unconfiguredClient(11, 1098, "Tibia 10.98", 57);
    unconfiguredClient.setDataSource(ItemDataSource::OTB);
    unconfiguredClient.setOtbMajor(3);

    ClientVersion srvClient(12, 772, "Tibia 7.72 SRV", 0);
    srvClient.setDataSource(ItemDataSource::SRV);

    SelectedMapInfo otbmMap;
    otbmMap.valid = true;
    otbmMap.items_major_version = 4;
    otbmMap.items_minor_version = 4;

    SelectedMapInfo secMap;
    secMap.valid = true;
    secMap.is_sec = true;

    // Live production path: buildRowCache -> doesClientMatchMap(ClientRowCache) -> buildRowPresentation(ClientRowCache)
    const auto protoRow = AvailableClientsPanel::buildRowCache(protoClient, 10);
    const auto unconfiguredRow = AvailableClientsPanel::buildRowCache(unconfiguredClient, 10);
    const auto srvRow = AvailableClientsPanel::buildRowCache(srvClient, 10);

    require(protoRow.configured && protoRow.files_valid && protoRow.is_default &&
                protoRow.folder_label == "avail_proto",
            "buildRowCache mismatch");
    require(AvailableClientsPanel::doesClientMatchMap(protoRow, &otbmMap),
            "Protobuf cached row with matching major/minor should match OTBM map");
    require(!AvailableClientsPanel::doesClientMatchMap(unconfiguredRow, &otbmMap),
            "Mismatched cached row should not match OTBM map");
    require(AvailableClientsPanel::doesClientMatchMap(srvRow, &secMap),
            "SRV cached row should match SEC map");
    require(!AvailableClientsPanel::doesClientMatchMap(protoRow, nullptr),
            "Null map info should not match");

    const auto rowDefMatch = AvailableClientsPanel::buildRowPresentation(protoRow, &otbmMap);
    require(rowDefMatch.badge_kind == ClientBadgeKind::DefaultAndMatch &&
                rowDefMatch.badge_text == "Default | Match" &&
                rowDefMatch.configured && rowDefMatch.files_valid,
            "Protobuf Default|Match presentation mismatch");
    require(rowDefMatch.subtitle.find("1525 | PROTO | avail_proto") != std::string::npos,
            "Protobuf subtitle mismatch: " + rowDefMatch.subtitle);

    const auto rowDefOnly = AvailableClientsPanel::buildRowPresentation(protoRow, nullptr);
    require(rowDefOnly.badge_kind == ClientBadgeKind::Default && rowDefOnly.badge_text == "Default",
            "Default-only badge mismatch");

    protoClient.setDefault(false);
    const auto protoNonDefRow = AvailableClientsPanel::buildRowCache(protoClient, 99);
    const auto rowMatchOnly = AvailableClientsPanel::buildRowPresentation(protoNonDefRow, &otbmMap);
    require(rowMatchOnly.badge_kind == ClientBadgeKind::Match && rowMatchOnly.badge_text == "Match",
            "Match-only badge mismatch");

    const auto rowUnconfigured = AvailableClientsPanel::buildRowPresentation(unconfiguredRow, &otbmMap);
    require(!rowUnconfigured.configured && !rowUnconfigured.files_valid &&
                rowUnconfigured.badge_kind == ClientBadgeKind::None &&
                rowUnconfigured.subtitle == "1098 | OTB | (Not configured)",
            "Unconfigured client row presentation mismatch: " + rowUnconfigured.subtitle);
}

void testStartupPeekAndCanLoadNow(const fs::path& tmp) {
    ChunkedMap map;
    map.createNew(512, 512, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4,
                  "Synthetic GZIP OTBM 5");
    {
        auto profile = map.getFormatProfile();
        profile.zone_system_id = std::string(ZoneSystems::kCanary);
        profile.compress_gzip = true;
        map.setFormatProfile(profile);
    }
    map.setSpawnFile("synth-monster.xml");
    map.setNpcFile("synth-npc.xml");
    map.setHouseFile("synth-house.xml");
    map.setZoneFile("synth-zones.xml");

    const fs::path gzPath = tmp / "synthetic_v5.otbm";
    const auto writeRes = OtbmWriter::write(gzPath, map, OtbmVersion::V5);
    require(writeRes.success, "Failed to write synthetic GZIP OTBM 5: " + writeRes.error);

    ClientVersionRegistry registry;
    ClientVersion cv(1, 1525, "15.25", 4);
    cv.setOtbMajor(4);
    cv.setDataSource(ItemDataSource::Protobuf);
    registry.addClient(cv);

    const SelectedMapInfo peeked = StartupController::peekSelectedMapInfo(gzPath, registry);
    require(peeked.valid, "peekSelectedMapInfo failed: " + peeked.description);
    require(peeked.is_compressed, "peekSelectedMapInfo is_compressed should be true");
    require(peeked.displayOtbmVersion() == 5u, "peekSelectedMapInfo displayOtbmVersion should be 5");
    require(peeked.width == 512u && peeked.height == 512u, "peekSelectedMapInfo dimensions mismatch");
    require(peeked.monster_file == "synth-monster.xml" &&
                peeked.npc_file == "synth-npc.xml" &&
                peeked.zone_file == "synth-zones.xml" &&
                peeked.house_file == "synth-house.xml",
            "peekSelectedMapInfo sidecar filenames mismatch");
    require(peeked.spawn_mode.has_value() &&
                *peeked.spawn_mode == SpawnStorageMode::SplitMonsterNpc,
            "peekSelectedMapInfo must populate spawn_mode=SplitMonsterNpc");

    // P0-08: TFS OTBM v3 with <spawns> sidecar + stray -npc.xml/-zones.xml must
    // stay Unified in StartupController::peekSelectedMapInfo
    const fs::path tfsDir = tmp / "tfs_stray_sidecars";
    fs::create_directories(tfsDir);
    ChunkedMap tfsMap;
    tfsMap.createNew(128, 128, 1098, 2, 3, 57);
    tfsMap.setSpawnFile("tfs_map-spawn.xml");
    {
        std::ofstream sp(tfsDir / "tfs_map-spawn.xml");
        sp << "<spawns></spawns>\n";
        std::ofstream strayNpc(tfsDir / "tfs_map-npc.xml");
        strayNpc << "<npcs></npcs>\n";
        std::ofstream strayZones(tfsDir / "tfs_map-zones.xml");
        strayZones << "<zones></zones>\n";
    }
    const fs::path tfsPath = tfsDir / "tfs_map.otbm";
    require(OtbmWriter::write(tfsPath, tfsMap, OtbmVersion::V3).success,
            "Failed to write TFS test map");
    const SelectedMapInfo tfsPeek = StartupController::peekSelectedMapInfo(tfsPath, registry);
    require(tfsPeek.valid && tfsPeek.spawn_mode == SpawnStorageMode::Unified,
            "P0-08: TFS map with stray Canary files must remain Unified");

    // Empty directory must NOT be reported as valid SEC map
    const fs::path emptyDir = tmp / "sec_empty";
    fs::create_directories(emptyDir);
    const SelectedMapInfo emptyPeek = StartupController::peekSelectedMapInfo(emptyDir, registry);
    require(!emptyPeek.valid,
            "Empty directory must not be reported as a valid SEC map");

    // SEC directory with at least one .sec file must populate valid is_sec flag
    const fs::path secDir = tmp / "sec_sample";
    fs::create_directories(secDir);
    {
        std::ofstream sf(secDir / "1000-1000-07.Sec");
        sf << "# empty sec placeholder\n";
    }
    const SelectedMapInfo secPeek = StartupController::peekSelectedMapInfo(secDir, registry);
    require(secPeek.valid && secPeek.is_sec,
            "SEC peekSelectedMapInfo must mark is_sec=true when .Sec files exist");

    // GZIP-compressed TFS map must match OTB client (not Protobuf),
    // and Canary V3 (3.62) / V4 (4.4) must be accepted by Protobuf client.
    {
        ClientVersionRegistry matchReg;
        ClientVersion otbCv;
        otbCv.setIndex(1u);
        otbCv.setVersion(1098u);
        otbCv.setName("Tibia 10.98");
        otbCv.setDataSource(ItemDataSource::OTB);
        otbCv.setOtbMajor(3u);
        otbCv.setOtbVersion(57u);
        otbCv.setMapVersionsSupported({2u});
        ClientVersion protoCv;
        protoCv.setIndex(2u);
        protoCv.setVersion(1525u);
        protoCv.setName("Tibia 15.25");
        protoCv.setDataSource(ItemDataSource::Protobuf);
        protoCv.setOtbMajor(4u);
        protoCv.setOtbVersion(4u);
        protoCv.setMapVersionsSupported({2u, 3u, 4u});
        require(matchReg.addClient(otbCv) && matchReg.addClient(protoCv),
                "matchReg addClient failed");
        ConfigService cfg;
        MapEditor::Presentation::StartupDashboardService dash(cfg, matchReg);
        SelectedMapInfo gzTfs;
        gzTfs.valid = true;
        gzTfs.is_compressed = true;
        gzTfs.otbm_version = 2u;
        gzTfs.items_major_version = 3u;
        gzTfs.items_minor_version = 57u;
        const auto* matched = dash.autoMatchClient(tfsPath, gzTfs);
        require(matched != nullptr && matched->getIndex() == 1u,
                "GZIP-compressed TFS map must auto-match OTB client, not Protobuf");
        SelectedMapInfo canaryV3;
        canaryV3.valid = true;
        canaryV3.otbm_version = 2u;
        canaryV3.items_major_version = 3u;
        canaryV3.items_minor_version = 62u;
        const auto compatV3 = dash.evaluateCompatibility(matchReg.getVersion(2u), canaryV3, {});
        require(compatV3.load_enabled && !compatV3.signature_mismatch,
                "Canary OTBM V3 (3.62) must be compatible with Protobuf client");
        SelectedMapInfo canaryV4;
        canaryV4.valid = true;
        canaryV4.otbm_version = 3u;
        canaryV4.items_major_version = 4u;
        canaryV4.items_minor_version = 4u;
        const auto compatV4 = dash.evaluateCompatibility(matchReg.getVersion(2u), canaryV4, {});
        require(compatV4.load_enabled && !compatV4.signature_mismatch,
                "Canary OTBM V4 (4.4) must be compatible with Protobuf client");
    }

    // Verify StartupDialog::setDetectedFluidMapping propagates into NewMapDialog state
    NewMapDialog nmd;
    nmd.setDetectedFluidMapping(FluidMapping::Canary);
    nmd.show();
    require(nmd.getState().detected_fluid_mapping == FluidMapping::Canary,
            "NewMapDialog::show() must propagate detected_fluid_mapping to NewMapPanel::State");

    // Verify StartupDialog::canLoadNow() gating
    StartupDialog dlg;
    require(!dlg.canLoadNow(), "Empty StartupDialog must not allow load");

    dlg.setSelectedMapInfo(peeked);
    dlg.setLoadEnabled(true);
    require(dlg.canLoadNow(), "Valid map + loadEnabled must allow load");

    dlg.setSelectedMapMissing(true);
    require(!dlg.canLoadNow(), "Missing map must block load");
    dlg.setSelectedMapMissing(false);

    dlg.setClientNotConfigured(true);
    require(!dlg.canLoadNow(), "Unconfigured client must block load");
    dlg.setClientNotConfigured(false);

    dlg.setLoadEnabled(false);
    dlg.setSignatureMismatch(true, "Items mismatch");
    require(!dlg.canLoadNow(), "Mismatch without ignore_signatures must block load");

    dlg.setIgnoreSignatures(true);
    require(dlg.isIgnoreSignatures() && dlg.canLoadNow(),
            "ignore_signatures=true must enable canLoadNow() on mismatch");

    dlg.setSignatureMismatch(false, "");
    require(!dlg.isIgnoreSignatures() && !dlg.canLoadNow(),
            "Clearing signature mismatch must clear ignore_signatures");
}

void testIssue45Tfs362AutoMatchPrefersOtbOverCanary(const fs::path& tmp) {
    const fs::path testRoot = tmp / "issue45_automatch";
    const fs::path protoDir = testRoot / "tibia1525";
    buildSyntheticProtobufFolder(protoDir);

    ClientVersionRegistry registry;
    ClientVersion otb1286(1u, 1286u, "Tibia 12.86", 62u);
    otb1286.setDataSource(ItemDataSource::OTB);
    otb1286.setOtbMajor(3u);
    otb1286.setMapVersionsSupported({1u, 2u});

    ClientVersion proto1525(2u, 1525u, "Tibia 15.25", 4u);
    proto1525.setDataSource(ItemDataSource::Protobuf);
    proto1525.setOtbMajor(4u);
    proto1525.setMapVersionsSupported({2u, 3u, 4u});
    proto1525.setClientPath(protoDir);
    proto1525.setMetadataFile("assets/catalog-content.json");
    proto1525.setSpritesFile("assets/catalog-content.json");
    require(registry.addClient(otb1286) && registry.addClient(proto1525),
            "Issue #45 registry setup failed");

    ConfigService cfg;
    StartupDashboardService dash(cfg, registry);
    MapEditor::Brushes::BrushRegistry brushReg;
    TilesetService tilesetSvc(brushReg);
    MapEditor::AppLogic::MapLoadingService loadingSvc(registry, brushReg, tilesetSvc);
    MapEditor::AppLogic::MapCompatibilityCoordinator coord(registry, loadingSvc);

    using namespace std::string_view_literals;
    const std::string corruptHouse("ants-npc.xml\r\x0f\0"
                                   "cants-house.xml"sv);
    const fs::path missingDir = testRoot / "missing_sidecar";
    for (OtbmVersion ver : {OtbmVersion::V2, OtbmVersion::V3}) {
        const fs::path mapPath =
            missingDir / (ver == OtbmVersion::V2 ? "cants_v2.otbm" : "cants_v3.otbm");
        writeRawOtbmHeader(mapPath, toRawOtbmVersion(ver), 3u, 62u,
                           "cants-monster.xml", corruptHouse);

        const SelectedMapInfo peeked =
            StartupDashboardService::peekSelectedMapInfo(mapPath, registry);
        require(peeked.valid && peeked.client_version == 1286u &&
                    peeked.spawn_mode == SpawnStorageMode::Unified &&
                    peeked.npc_file.empty() && peeked.zone_file.empty(),
                "Issue #45: peekSelectedMapInfo must select 12.86 OTB & Unified for missing cants-monster.xml");

        const auto* matched = dash.autoMatchClient(mapPath, peeked);
        require(matched != nullptr && matched->getIndex() == 1u,
                "Issue #45: autoMatchClient must select OTB 3.62 (12.86), not Canary 1525");

        const uint32_t recentIdx = coord.detectRecentClientIndex(mapPath, {});
        require(recentIdx == 1u,
                "Issue #45: detectRecentClientIndex must select OTB 3.62 (12.86), not Canary 1525");
    }

    // Contrast: when cants-monster.xml physically exists with <monsters> root,
    // both startup auto-match and recent-map detection must still pick Canary 1525.
    const fs::path presentDir = testRoot / "present_sidecar";
    writeText(presentDir / "cants-monster.xml", "<monsters/>");
    const fs::path presentPath = presentDir / "cants_v3.otbm";
    writeRawOtbmHeader(presentPath, toRawOtbmVersion(OtbmVersion::V3), 3u, 62u,
                       "cants-monster.xml", corruptHouse);

    const SelectedMapInfo presentPeek =
        StartupDashboardService::peekSelectedMapInfo(presentPath, registry);
    require(presentPeek.valid && presentPeek.client_version == 1525u &&
                presentPeek.spawn_mode == SpawnStorageMode::SplitMonsterNpc,
            "Issue #45 contrast: existing <monsters> XML must peek as Canary 1525 SplitMonsterNpc");

    const auto* presentMatched = dash.autoMatchClient(presentPath, presentPeek);
    require(presentMatched != nullptr && presentMatched->getIndex() == 2u,
            "Issue #45 contrast: existing <monsters> XML must autoMatch Protobuf 1525");

    const uint32_t presentRecentIdx = coord.detectRecentClientIndex(presentPath, {});
    require(presentRecentIdx == 2u,
            "Issue #45 contrast: existing <monsters> XML must detectRecentClientIndex Protobuf 1525");
}

} // namespace

TME_TEST_MAIN(StartupClientConfigTests) {
    try {
        TempDirGuard tmp("tme-startup-client-config-tests");
        testClientConfigurationControllerAndSync(tmp.path);
        testNewMapPanel(tmp.path);
        testRecentMapsPanel(tmp.path);
        testAvailableClientsPanel(tmp.path);
        testStartupPeekAndCanLoadNow(tmp.path);
        testIssue45Tfs362AutoMatchPrefersOtbOverCanary(tmp.path);
        std::cout << "StartupClientConfigTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "StartupClientConfigTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
