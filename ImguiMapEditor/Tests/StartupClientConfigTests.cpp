#include "Controllers/StartupController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "UI/DTOs/RecentMapEntry.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/Startup/AvailableClientsPanel.h"
#include "UI/Dialogs/Startup/RecentMapsPanel.h"
#include "UI/Dialogs/Startup/SelectedMapPanel.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Panels/NewMapPanel.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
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
    require(NewMapPanel::clampOtbmVersion(-5) == 0u, "clampOtbmVersion(-5) != 0");
    for (int raw = 0; raw <= static_cast<int>(kOtbmVersionMax); ++raw) {
        require(NewMapPanel::clampOtbmVersion(raw) == static_cast<uint32_t>(raw),
                "clampOtbmVersion should preserve 0..kOtbmVersionMax");
    }
    require(NewMapPanel::clampOtbmVersion(static_cast<int>(kOtbmVersionMax + 1u)) ==
                kOtbmVersionMax,
            "clampOtbmVersion(kOtbmVersionMax+1) != kOtbmVersionMax");
    require(NewMapPanel::clampOtbmVersion(99) == kOtbmVersionMax,
            "clampOtbmVersion(99) != kOtbmVersionMax");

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
                state.format_profile.use_attribute_map &&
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
                !cvState.format_profile.use_attribute_map &&
                !cvState.format_profile.usesSplitSpawns() &&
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

    require(AvailableClientsPanel::doesClientMatchMap(protoClient, &otbmMap),
            "Protobuf client with matching major/minor should match OTBM map");
    require(!AvailableClientsPanel::doesClientMatchMap(unconfiguredClient, &otbmMap),
            "Mismatched client should not match OTBM map");
    require(AvailableClientsPanel::doesClientMatchMap(srvClient, &secMap),
            "SRV client should match SEC map");
    require(!AvailableClientsPanel::doesClientMatchMap(protoClient, nullptr),
            "Null map info should not match");

    const auto rowDefMatch = AvailableClientsPanel::buildRowPresentation(protoClient, 10, &otbmMap);
    require(rowDefMatch.badge_kind == ClientBadgeKind::DefaultAndMatch &&
                rowDefMatch.badge_text == "Default | Match" &&
                rowDefMatch.configured && rowDefMatch.files_valid,
            "Protobuf Default|Match presentation mismatch");
    require(rowDefMatch.subtitle.find("1525 | PROTO | avail_proto") != std::string::npos,
            "Protobuf subtitle mismatch: " + rowDefMatch.subtitle);

    const auto rowDefOnly = AvailableClientsPanel::buildRowPresentation(protoClient, 10, nullptr);
    require(rowDefOnly.badge_kind == ClientBadgeKind::Default && rowDefOnly.badge_text == "Default",
            "Default-only badge mismatch");

    protoClient.setDefault(false);
    const auto rowMatchOnly = AvailableClientsPanel::buildRowPresentation(protoClient, 99, &otbmMap);
    require(rowMatchOnly.badge_kind == ClientBadgeKind::Match && rowMatchOnly.badge_text == "Match",
            "Match-only badge mismatch");

    const auto rowUnconfigured = AvailableClientsPanel::buildRowPresentation(unconfiguredClient, 10, &otbmMap);
    require(!rowUnconfigured.configured && !rowUnconfigured.files_valid &&
                rowUnconfigured.badge_kind == ClientBadgeKind::None &&
                rowUnconfigured.subtitle == "1098 | OTB | (Not configured)",
            "Unconfigured client row presentation mismatch: " + rowUnconfigured.subtitle);

    // Cached-row presentation (zero per-frame FS I/O)
    protoClient.setDefault(true);
    const auto cachedRow = AvailableClientsPanel::buildRowCache(protoClient, 10);
    require(cachedRow.configured && cachedRow.files_valid && cachedRow.is_default &&
                cachedRow.folder_label == "avail_proto",
            "buildRowCache mismatch");
    require(AvailableClientsPanel::doesClientMatchMap(cachedRow, &otbmMap),
            "Cached row doesClientMatchMap mismatch");
    const auto cachedPres = AvailableClientsPanel::buildRowPresentation(cachedRow, &otbmMap);
    require(cachedPres.badge_kind == ClientBadgeKind::DefaultAndMatch &&
                cachedPres.files_valid && cachedPres.configured,
            "Cached row buildRowPresentation mismatch");
    AvailableClientsPanel panel;
    panel.setCachedRows({cachedRow});
    require(panel.getCachedRows().size() == 1u && panel.getCachedRows()[0].index == 10u,
            "AvailableClientsPanel cached rows storage mismatch");
}

void testStartupPeekAndCanLoadNow(const fs::path& tmp) {
    ChunkedMap map;
    map.createNew(512, 512, 1525, static_cast<uint32_t>(OtbmVersion::V5), 4, 4,
                  "Synthetic GZIP OTBM 5");
    {
        auto profile = map.getFormatProfile();
        profile.zone_system_id = std::string(ZoneSystems::kCanary);
        map.setFormatProfile(profile);
    }
    map.setCompressed(true);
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
    require(peeked.server_family.has_value() &&
                *peeked.server_family == ServerFamily::Canary,
            "peekSelectedMapInfo must populate server_family=Canary");
    require(peeked.use_attribute_map.has_value() && !(*peeked.use_attribute_map),
            "GZIP Crystal-style V5 without attr 128 must set use_attribute_map=false");
    require(peeked.spawn_mode.has_value() &&
                *peeked.spawn_mode == SpawnStorageMode::SplitMonsterNpc,
            "peekSelectedMapInfo must populate spawn_mode=SplitMonsterNpc");
    require(peeked.zone_system_id == ZoneSystems::kCanary,
            "peekSelectedMapInfo must populate zone_system_id=canary");
    require(peeked.format_summary ==
                "Canary | OTBM v5 | GZIP | Split Spawns | Canary Zones",
            "peekSelectedMapInfo format_summary mismatch: " + peeked.format_summary);
    require(SelectedMapPanel::formatSummary(peeked) ==
                "Canary | OTBM v5 | GZIP | Split Spawns | Canary Zones",
            "SelectedMapPanel::formatSummary mismatch: " +
                SelectedMapPanel::formatSummary(peeked));

    // P0-08: TFS OTBM v3 with <spawns> sidecar + stray -npc.xml/-zones.xml must
    // stay TFS / Unified / no zones in StartupController::peekSelectedMapInfo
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
    require(tfsPeek.valid && tfsPeek.server_family == ServerFamily::Tfs &&
                tfsPeek.spawn_mode == SpawnStorageMode::Unified &&
                tfsPeek.zone_system_id.empty() &&
                tfsPeek.use_attribute_map == false,
            "P0-08: TFS map with stray Canary files must remain TFS/Unified/no-zones");

    // SEC directory must populate Srv 3-axis summary fields
    const fs::path secDir = tmp / "sec_sample";
    fs::create_directories(secDir);
    const SelectedMapInfo secPeek = StartupController::peekSelectedMapInfo(secDir, registry);
    require(secPeek.valid && secPeek.is_sec &&
                secPeek.server_family == ServerFamily::Srv &&
                secPeek.format_summary == "SRV | SEC",
            "SEC peekSelectedMapInfo 3-axis fields mismatch");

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

fs::path resolveTestyDir() {
    fs::path testyDir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
    char* raw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
        if (*raw != '\0') {
            testyDir = raw;
        }
        std::free(raw);
    }
#else
    if (const char* envDir = std::getenv("TME_TESTY_DIR")) {
        if (*envDir != '\0') {
            testyDir = envDir;
        }
    }
#endif
    return testyDir;
}

void testConditionalTesty() {
    const fs::path worldOtbm = resolveTestyDir() / "tibia-client-15.25.0a00a0" / "world.otbm";
    if (!fs::exists(worldOtbm)) {
        std::cout << "[StartupClientConfigTests] Skipping Testy check (world.otbm not found)\n";
        return;
    }

    ClientVersionRegistry registry;
    const SelectedMapInfo info = StartupController::peekSelectedMapInfo(worldOtbm, registry);
    require(info.valid, "Testy peekSelectedMapInfo failed: " + info.description);
    require(info.is_compressed, "Testy world.otbm should report is_compressed == true");
    require(info.displayOtbmVersion() == 5u, "Testy world.otbm displayOtbmVersion should be 5");
    require(info.monster_file == "world-monster.xml",
            "Testy monster_file mismatch: " + info.monster_file);
    require(info.npc_file == "world-npc.xml",
            "Testy npc_file mismatch: " + info.npc_file);
    require(info.zone_file == "world-zones.xml",
            "Testy zone_file mismatch: " + info.zone_file);

    std::cout << "[Testy 15.25] peek world.otbm: " << info.width << "x" << info.height
              << " otbm=v" << info.displayOtbmVersion()
              << " gz=" << (info.is_compressed ? "true" : "false") << "\n";
}

} // namespace

int main() {
    try {
        TempDirGuard tmp("tme-startup-client-config-tests");
        testClientConfigurationControllerAndSync(tmp.path);
        testNewMapPanel(tmp.path);
        testRecentMapsPanel(tmp.path);
        testAvailableClientsPanel(tmp.path);
        testStartupPeekAndCanLoadNow(tmp.path);
        testConditionalTesty();
        std::cout << "StartupClientConfigTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "StartupClientConfigTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
