#pragma once

#include "Core/IPlatformPaths.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "IO/AtomicFile.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Replace/ReplaceRulesStore.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Tests/ClientConfigRemediationFixtures.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <toml++/toml.hpp>
#include <utility>
#include <vector>

namespace RemediationCoreTests {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace RemediationTestFixtures;

inline void testAtomicFileWrites(const fs::path& tmp) {
    const fs::path nested = tmp / "atomic_parent" / "sub" / "sample.toml";
    const auto r1 = writeFileAtomically(nested, "key = \"first\"\n", false);
    require(r1.ok && fs::exists(nested) && readTextFile(nested) == "key = \"first\"\n",
            "writeFileAtomically failed to create parent dirs or write initial file");

    const auto r2 = writeFileAtomically(nested, "key = \"second\"\n", true);
    const fs::path bak = nested.string() + ".bak";
    require(r2.ok && readTextFile(nested) == "key = \"second\"\n",
            "writeFileAtomically atomic replace failed");
    require(fs::exists(bak) && readTextFile(bak) == "key = \"first\"\n",
            "writeFileAtomically did not create expected .bak backup");

    for (const auto& entry : fs::directory_iterator(nested.parent_path())) {
        require(entry.path().extension() != ".tmp", "Leftover .tmp file after atomic write");
    }

    const fs::path dirTarget = tmp / "existing_dir_target";
    fs::create_directories(dirTarget);
    const auto rFailDir = writeFileAtomically(dirTarget, "bad", false);
    require(!rFailDir.ok && !rFailDir.error.empty(), "Writing to existing directory must fail cleanly");

    const auto rFailEmpty = writeFileAtomically({}, "bad", false);
    require(!rFailEmpty.ok && !rFailEmpty.error.empty(), "Writing to empty path must fail cleanly");
}

inline void testStoragePaths(const fs::path& tmp) {
    const StoragePaths defaults;
    const fs::path exeDir = defaults.getExecutableDir();
    require(!exeDir.empty() && fs::is_directory(exeDir), "getExecutableDir must return valid directory");

    const bool expectedPortable =
        fs::exists(exeDir / "portable.flag") || fs::exists(exeDir / "clients_saved.toml");
    require(defaults.isPortableMode() == expectedPortable, "isPortableMode contract mismatch");

    const fs::path userDir = defaults.getUserConfigDir();
    require(!userDir.empty(), "getUserConfigDir must be non-empty");
    if (expectedPortable) {
        require(userDir == exeDir, "Portable mode must resolve userConfigDir to executable dir");
    }
    require(defaults.getConfigTomlPath().filename() == "config.toml", "config.toml filename mismatch");
    require(defaults.getClientsSavedTomlPath().filename() == "clients_saved.toml",
            "clients_saved.toml filename mismatch");
    require(defaults.getHotkeysTomlPath().filename() == "hotkeys.toml", "hotkeys.toml filename mismatch");
    require(defaults.getImGuiIniPath().filename() == "imgui.ini", "imgui.ini filename mismatch");
    require(!defaults.getBundledDataDir().empty(), "getBundledDataDir must be non-empty");
    require(fs::is_regular_file(defaults.findBundledTemplatesToml()),
            "findBundledTemplatesToml failed to locate clients_templates.toml");
    require(fs::is_regular_file(defaults.findBundledHotkeysToml()),
            "findBundledHotkeysToml failed to locate hotkeys.toml");
    require(fs::is_directory(defaults.resolveVersionDataDir("1098")),
            "resolveVersionDataDir(\"1098\") failed");
    require(fs::is_directory(defaults.resolveVersionDataDir("data/1098")),
            "resolveVersionDataDir(\"data/1098\") failed");
    require(defaults.resolveVersionDataDir("nonexistent_version_99999").empty(),
            "Unknown version data dir must return empty path");

    // Injected IPlatformPaths DI contract: zero process-global state, full test isolation
    struct FakePlatformPaths final : MapEditor::Core::IPlatformPaths {
        fs::path base_dir;
        fs::path pref_dir;
        FakePlatformPaths(fs::path base, fs::path pref)
            : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
        fs::path getBaseDir() const override { return base_dir; }
        fs::path getPrefDir() const override { return pref_dir; }
    };

    const fs::path rootA = tmp / "storage_di_a";
    const fs::path rootB = tmp / "storage_di_b";
    fs::create_directories(rootA / "bin");
    fs::create_directories(rootA / "pref");
    fs::create_directories(rootB / "bin");
    fs::create_directories(rootB / "pref");

    FakePlatformPaths fakeA{rootA / "bin", rootA / "pref"};
    FakePlatformPaths fakeB{rootB / "bin", rootB / "pref"};
    const StoragePaths pathsA(&fakeA);
    const StoragePaths pathsB(&fakeB);

    require(!pathsA.isPortableMode() && !pathsB.isPortableMode(),
            "Fresh injected base dirs must not be in portable mode");
    require(pathsA.getExecutableDir() == (rootA / "bin").lexically_normal() &&
                pathsB.getExecutableDir() == (rootB / "bin").lexically_normal(),
            "Simultaneous StoragePaths instances must resolve independent base dirs");
    require(pathsA.getUserConfigDir() == (rootA / "pref").lexically_normal() &&
                pathsB.getUserConfigDir() == (rootB / "pref").lexically_normal(),
            "Non-portable StoragePaths must resolve userConfigDir to injected prefDir");
    require(pathsA.getConfigTomlPath() == (rootA / "pref" / "config.toml").lexically_normal() &&
                pathsA.getClientsSavedTomlPath() == (rootA / "pref" / "clients_saved.toml").lexically_normal() &&
                pathsA.getHotkeysTomlPath() == (rootA / "pref" / "hotkeys.toml").lexically_normal() &&
                pathsA.getPreviewItemsTomlPath() == (rootA / "pref" / "preview_items.toml").lexically_normal() &&
                pathsA.getReplaceRulesTomlPath() == (rootA / "pref" / "replace_rules.toml").lexically_normal() &&
                pathsA.getImGuiIniPath() == (rootA / "pref" / "imgui.ini").lexically_normal() &&
                pathsA.getVisualSimilarityCacheDir() ==
                    (rootA / "bin" / "data" / "visual_similarity_cache").lexically_normal(),
            "Injected StoragePaths derived file paths mismatch");

    // Portable flag in A affects ONLY pathsA, never pathsB
    writeTextFile(rootA / "bin" / "portable.flag", "");
    require(pathsA.isPortableMode() &&
                pathsA.getUserConfigDir() == (rootA / "bin").lexically_normal(),
            "portable.flag must enable portable mode on pathsA");
    require(!pathsB.isPortableMode() &&
                pathsB.getUserConfigDir() == (rootB / "pref").lexically_normal(),
            "pathsA portable.flag must never leak into pathsB");
    std::error_code ec;
    fs::remove(rootA / "bin" / "portable.flag", ec);

    // clients_saved.toml in base dir also enables portable mode
    writeTextFile(rootA / "bin" / "clients_saved.toml", "");
    require(pathsA.isPortableMode() &&
                pathsA.getUserConfigDir() == (rootA / "bin").lexically_normal(),
            "clients_saved.toml in base dir must enable portable mode");
    fs::remove(rootA / "bin" / "clients_saved.toml", ec);

    // Default-constructed ConfigService is in-memory only and never touches disk on destruction
    {
        ConfigService memOnly;
        require(memOnly.getConfigPath().empty(), "Default ConfigService must be in-memory only");
        memOnly.set("test.ephemeral", true);
    }

    // SettingsRegistry + HotkeyRegistry + ReplaceRulesStore strictly honor injected StoragePaths
    {
        SettingsRegistry settings(pathsB);
        require(settings.load(), "SettingsRegistry(pathsB)::load failed");
        require(settings.getConfig().getConfigPath() == pathsB.getConfigTomlPath(),
                "SettingsRegistry must bind ConfigService to injected StoragePaths");
        require(settings.getVersionRegistry().getClientsFilePath() == pathsB.getClientsSavedTomlPath(),
                "SettingsRegistry must bind ClientVersionRegistry to injected StoragePaths");
        require(settings.getHotkeyRegistry().getUserConfigPath() == pathsB.getHotkeysTomlPath(),
                "SettingsRegistry must bind HotkeyRegistry to injected StoragePaths");
        settings.getConfig().set("test.isolated", true);
        settings.save();
        require(fs::exists(pathsB.getConfigTomlPath()),
                "SettingsRegistry::save must write config.toml inside injected pref dir");

        settings.getHotkeyRegistry().resetToDefaults();
        require(settings.getHotkeyRegistry().getUserConfigPath() == pathsB.getHotkeysTomlPath(),
                "HotkeyRegistry::resetToDefaults must preserve injected user config path");
        require(settings.getHotkeyRegistry().saveToUserConfig() &&
                    fs::exists(pathsB.getHotkeysTomlPath()),
                "HotkeyRegistry::saveToUserConfig must write inside injected pref dir");
        require(!fs::exists(pathsA.getConfigTomlPath()) && !fs::exists(pathsA.getHotkeysTomlPath()),
                "Writes through pathsB must never touch pathsA");
    }

    // ClientVersionRegistry preserves explicit temp-path override over injected StoragePaths
    {
        const fs::path overrideClients = tmp / "explicit_override_clients.toml";
        ClientVersionRegistry overrideReg(pathsB);
        overrideReg.setClientsFilePath(overrideClients);
        ConfigService dummyCfg;
        require(overrideReg.loadDefaults(dummyCfg), "ClientVersionRegistry::loadDefaults failed");
        require(overrideReg.getClientsFilePath() == overrideClients,
                "ClientVersionRegistry::loadDefaults must preserve pre-set clients_file_path_");
    }

    // ReplaceRulesStore constructed from StoragePaths targets injected pref dir
    {
        const MapEditor::Services::Replace::ReplaceRulesStore store(pathsB);
        require(store.getStoragePath() == pathsB.getReplaceRulesTomlPath(),
                "ReplaceRulesStore(StoragePaths) must resolve replace_rules.toml in injected pref dir");
    }
}

inline void testConfigServiceTomlRoundTrip(const fs::path& tmp) {
    const fs::path cfgPath = tmp / "cfg_rt" / "config.toml";
    {
        ConfigService cfg;
        cfg.setConfigPath(cfgPath);
        cfg.set("view.show_grid", true);
        cfg.set("view.zoom", 1.75);
        cfg.set("app.theme", std::string("Darcula"));
        cfg.set("app.max_undo", 250);
        cfg.setWindowState(1600, 900, true);
        cfg.set("custom_flag", true);
        cfg.set("recent_tags", std::vector<std::string>{"alpha", "beta", "gamma"});

        toml::array recentArr;
        toml::table m1;
        m1.insert("path", "C:/maps/world.otbm");
        m1.insert("client_version", int64_t{1525});
        recentArr.push_back(std::move(m1));
        setConfigArray(cfg, "recent_maps", std::move(recentArr));
        require(cfg.save(), "ConfigService::save failed");
    }

    require(fs::exists(cfgPath) && !fs::exists(cfgPath.parent_path() / "config.json"),
            "ConfigService must write TOML only with zero JSON files");

    const toml::table raw = toml::parse_file(cfgPath.string());
    require(raw["view"].is_table() && raw["app"].is_table() && raw["window"].is_table() &&
                raw["general"].is_table() && raw["recent_maps"].is_array(),
            "Saved TOML missing expected [view]/[app]/[window]/[general]/[[recent_maps]] sections");

    ConfigService loaded;
    loaded.setConfigPath(cfgPath);
    require(loaded.load(), "ConfigService::load failed");
    require(loaded.get<bool>("view.show_grid", false) && loaded.get<double>("view.zoom", 0.0) == 1.75,
            "[view] round-trip mismatch");
    require(loaded.get<std::string>("app.theme") == "Darcula" && loaded.get<int>("app.max_undo", 0) == 250,
            "[app] round-trip mismatch");
    require(loaded.getWindowWidth() == 1600 && loaded.getWindowHeight() == 900 && loaded.getWindowMaximized(),
            "[window] round-trip mismatch");
    require(loaded.get<bool>("custom_flag", false),
            "[general] round-trip mismatch");
    const auto tags = loaded.get<std::vector<std::string>>("recent_tags");
    require(tags == std::vector<std::string>({"alpha", "beta", "gamma"}), "vector<string> round-trip mismatch");
    const auto* recentMaps = getConfigArray(loaded, "recent_maps");
    require(recentMaps && recentMaps->size() == 1u &&
                (*recentMaps)[0].as_table()->at("path").value_or(std::string{}) == "C:/maps/world.otbm",
            "[[recent_maps]] round-trip mismatch");
}

inline void testClientVersionPersistenceToml(const fs::path& tmp) {
#ifdef REMEDIATION_TESTS_SOURCE_DIR
    const auto templates = ClientVersionPersistence::loadTemplatesFromToml(
        fs::path(REMEDIATION_TESTS_SOURCE_DIR) / "clients_templates.toml");
    require(templates.size() == 140u,
            "Expected 140 templates in clients_templates.toml, got " + std::to_string(templates.size()));

    bool saw855 = false;
    int proto1330To1530 = 0;
    for (const auto& t : templates) {
        if (t.name == "8.55" && t.version == 855u) {
            require(t.dat_format == DatFormat::Format86, "8.55 template must have DatFormat::Format86");
            saw855 = true;
        }
        if (t.version >= 1330u && t.version <= 1530u) {
            require(t.data_source == ItemDataSource::Protobuf, "13.30-15.30 must be Protobuf");
            require(std::find(t.otbm_versions.begin(), t.otbm_versions.end(), 4u) != t.otbm_versions.end(),
                    "13.30-15.30 must support raw OTBM 4 (OTBM 5)");
            ++proto1330To1530;
        }
    }
    require(saw855 && proto1330To1530 == 8, "Missing 8.55 or 13.30-15.30 Protobuf templates");
#endif

    // Verify loadFromToml skips version == 0
    const fs::path withZero = tmp / "with_zero.toml";
    writeTextFile(withZero,
                  "[[clients]]\nindex = 1\nname = \"BadZero\"\nversion = 0\nconfigType = \"otb\"\n\n"
                  "[[clients]]\nindex = 2\nname = \"Valid1098\"\nversion = 1098\nconfigType = \"otb\"\n"
                  "otbmVersions = [1, 5]\ndefault = true\n");
    const auto [loadedZero, defZero] = ClientVersionPersistence::loadFromToml(withZero);
    require(loadedZero.size() == 1u && loadedZero.contains(2u) && defZero == 2u,
            "loadFromToml must skip version == 0 entries");
    require(loadedZero.at(2u).getMapVersionsSupported() == std::vector<uint32_t>({0u, 4u}),
            "1-based TOML otbmVersions [1, 5] must map to internal [0, 4]");

    // Export / Import round-trip with strip_local_paths true vs false
    ClientVersion prof(10, 1098, "Custom 10.98", 57);
    prof.setOtbMajor(3);
    prof.setDataSource(ItemDataSource::OTB);
    prof.setDatFormat(DatFormat::Format1057);
    prof.setClientPath(tmp / "local_client");
    prof.setMetadataFile((tmp / "local_client" / "My.dat").string());
    prof.setSpritesFile((tmp / "local_client" / "My.spr").string());
    prof.setCustomItemsDbPath(tmp / "ext" / "items.otb");
    prof.setCustomItemsXmlPath(tmp / "ext" / "items.xml");
    prof.setExtended(false);
    prof.setFrameDurations(false);
    prof.setFrameGroups(false);

    const fs::path strippedPath = tmp / "export_stripped.toml";
    const fs::path fullPath = tmp / "export_full.toml";
    require(ClientVersionPersistence::exportProfileToToml(strippedPath, prof, true),
            "exportProfileToToml(strip=true) failed");
    require(ClientVersionPersistence::exportProfileToToml(fullPath, prof, false),
            "exportProfileToToml(strip=false) failed");

    const auto impStripped = ClientVersionPersistence::importProfileFromToml(strippedPath);
    require(impStripped.has_value(), "importProfileFromToml(stripped) failed");
    require(impStripped->getClientPath().empty() && impStripped->getCustomItemsDbPath().empty() &&
                impStripped->getCustomItemsXmlPath().empty() && impStripped->getMetadataFile() == "My.dat" &&
                impStripped->getSpritesFile() == "My.spr",
            "strip_local_paths=true must strip client/items paths and keep asset filenames");
    require(!impStripped->supportsExtendedSprites() && !impStripped->supportsFrameDurations() &&
                !impStripped->supportsFrameGroups(),
            "Explicit false feature overrides must survive TOML export/import");

    const auto impFull = ClientVersionPersistence::importProfileFromToml(fullPath);
    require(impFull.has_value() && impFull->getClientPath() == prof.getClientPath() &&
                impFull->getCustomItemsDbPath() == prof.getCustomItemsDbPath() &&
                impFull->getCustomItemsXmlPath() == prof.getCustomItemsXmlPath(),
            "strip_local_paths=false must preserve all local paths");
}

inline void testDomainClientVersion(const fs::path& tmp) {
    ClientVersion cv(1, 1098, "10.98", 57);
    cv.setDatFormat(DatFormat::Format1057);
    cv.setMapVersionsSupported({0u});
    require(cv.getOtbmVersion() == 0u && cv.getMapVersionsSupported() == std::vector<uint32_t>({0u}),
            "setMapVersionsSupported({0}) must store raw version 0");

    // Explicit false overrides on version 1098
    require(cv.supportsExtendedSprites() && cv.supportsFrameDurations() && cv.supportsFrameGroups(),
            "1098 defaults should support extended/durations/groups");
    cv.setExtended(false);
    cv.setFrameDurations(false);
    cv.setFrameGroups(false);
    require(!cv.supportsExtendedSprites() && !cv.supportsFrameDurations() && !cv.supportsFrameGroups(),
            "Explicit false overrides must disable features even on 1098");
    cv.setExtendedOverride(std::nullopt);
    cv.setFrameDurationsOverride(std::nullopt);
    cv.setFrameGroupsOverride(std::nullopt);
    require(cv.supportsExtendedSprites() && cv.supportsFrameDurations() && cv.supportsFrameGroups(),
            "Clearing feature overrides must restore defaults");

    // custom_items_xml_path_ value copy semantics
    const fs::path xmlA = tmp / "a" / "items.xml";
    const fs::path xmlB = tmp / "b" / "items.xml";
    cv.setCustomItemsXmlPath(xmlA);
    const ClientVersion snapshot = cv;
    cv.setCustomItemsXmlPath(xmlB);
    require(cv.getCustomItemsXmlPath() == xmlB && snapshot.getCustomItemsXmlPath() == xmlA,
            "ClientVersion value copy must preserve custom_items_xml_path_");

    // getItemMetadataPath(ItemDataSource::SRV) override
    const fs::path dataRoot = tmp / "bundled_data";
    const fs::path clientDir = tmp / "srv_override_client";
    writeTextFile(dataRoot / "760" / "items.srv", "srv");
    writeTextFile(clientDir / "Tibia.dat", "dat");
    writeTextFile(clientDir / "Tibia.spr", "spr");
    writeTextFile(tmp / "ext_db" / "items.otb", "otb");
    writeTextFile(tmp / "ext_db" / "items.srv", "srv2");

    ClientVersion otbCv(2, 760, "7.60", 1);
    otbCv.setDataSource(ItemDataSource::OTB);
    otbCv.setDataDirectory("760");
    otbCv.setClientPath(clientDir);
    require(otbCv.getItemMetadataPath(ItemDataSource::SRV, dataRoot) == dataRoot / "760" / "items.srv",
            "getItemMetadataPath(SRV) must resolve bundled items.srv");
    otbCv.setCustomItemsDbPath(tmp / "ext_db" / "items.otb");
    require(otbCv.getItemMetadataPath(ItemDataSource::SRV, dataRoot) == tmp / "ext_db" / "items.srv",
            "getItemMetadataPath(SRV) should resolve sibling items.srv when custom OTB set");
    require(otbCv.isConfigured() && otbCv.getClientPath() == clientDir,
            "isConfigured with external items.otb must remain true and preserve clientPath");

    // Empty clientPath with explicit absolute DAT/SPR is still configured
    ClientVersion absOnly(3, 1098, "AbsOnly", 57);
    absOnly.setDataSource(ItemDataSource::DAT);
    absOnly.setMetadataFile((clientDir / "Tibia.dat").string());
    absOnly.setSpritesFile((clientDir / "Tibia.spr").string());
    require(absOnly.isConfigured(), "Explicit absolute DAT+SPR must report isConfigured()");
}

inline void testAppSettingsAndTypography(const fs::path& tmp) {
    namespace Typo = MapEditor::UI::Typography;
    static_assert(AppSettings::DEFAULT_UI_FONT_SIZE == Typo::DEFAULT_BASE_SIZE);
    static_assert(AppSettings::MIN_UI_FONT_SIZE == Typo::MIN_BASE_SIZE);
    static_assert(AppSettings::MAX_UI_FONT_SIZE == Typo::MAX_BASE_SIZE);

    AppSettings settings;
    require(settings.getUiFontSize() == 15.0f, "Default uiFontSize must be 15.0f");
    settings.setUiFontSize(8.0f);
    require(settings.getUiFontSize() == 12.0f, "uiFontSize below 12 must clamp to 12");
    settings.setUiFontSize(28.0f);
    require(settings.getUiFontSize() == 20.0f, "uiFontSize above 20 must clamp to 20");
    settings.setUiFontSize(std::numeric_limits<float>::quiet_NaN());
    require(settings.getUiFontSize() == 15.0f, "NaN uiFontSize must fall back to default 15");
    settings.setUiFontSize(std::numeric_limits<float>::infinity());
    require(settings.getUiFontSize() == 15.0f, "Inf uiFontSize must fall back to default 15");
    settings.setUiFontSize(17.0f);
    require(settings.getUiFontSize() == 17.0f, "Valid uiFontSize 17 must be preserved");

    // config.toml round-trip + out-of-range TOML clamping
    const fs::path cfgPath = tmp / "app_typo_rt" / "config.toml";
    {
        ConfigService cfg;
        cfg.setConfigPath(cfgPath);
        settings.saveToConfig(cfg);
        require(cfg.save(), "Failed to save AppSettings config.toml");
    }
    {
        ConfigService cfg;
        cfg.setConfigPath(cfgPath);
        require(cfg.load(), "Failed to reload AppSettings config.toml");
        AppSettings loaded;
        loaded.loadFromConfig(cfg);
        require(loaded.getUiFontSize() == 17.0f, "app.uiFontSize round-trip mismatch");

        cfg.set("app.uiFontSize", 6.0f);
        loaded.loadFromConfig(cfg);
        require(loaded.getUiFontSize() == 12.0f, "Loaded app.uiFontSize < 12 must clamp to 12");

        cfg.set("app.uiFontSize", 42.0f);
        loaded.loadFromConfig(cfg);
        require(loaded.getUiFontSize() == 20.0f, "Loaded app.uiFontSize > 20 must clamp to 20");
    }

    // Typography role math (Small = Base - 2, Body = Base, Title = Base + 2),
    // clamping, headless no-context fallback, and per-ImGuiContext isolation
    namespace Ui = MapEditor::UI;
    require(Typo::clampBaseSize(5.0f) == 12.0f && Typo::clampBaseSize(99.0f) == 20.0f &&
                Typo::clampBaseSize(std::numeric_limits<float>::quiet_NaN()) == 15.0f,
            "Typography::clampBaseSize bounds mismatch");

    // Distinct non-identical bodies prevent linker /OPT:ICF from folding callback addresses.
    const ImDrawCallback dummyNearestA = [](const ImDrawList*, const ImDrawCmd* cmd) {
        if (cmd && cmd->UserCallbackData) *static_cast<int*>(cmd->UserCallbackData) = 1;
    };
    const ImDrawCallback dummyResetA = [](const ImDrawList*, const ImDrawCmd* cmd) {
        if (cmd && cmd->UserCallbackData) *static_cast<int*>(cmd->UserCallbackData) = 2;
    };
    const ImDrawCallback dummyNearestB = [](const ImDrawList*, const ImDrawCmd* cmd) {
        if (cmd && cmd->UserCallbackData) *static_cast<int*>(cmd->UserCallbackData) = 3;
    };
    const ImDrawCallback dummyResetB = [](const ImDrawList*, const ImDrawCmd* cmd) {
        if (cmd && cmd->UserCallbackData) *static_cast<int*>(cmd->UserCallbackData) = 4;
    };
    require(dummyNearestA != dummyResetA && dummyNearestA != dummyNearestB &&
                dummyResetA != dummyResetB,
            "Distinct test sampler callbacks must have distinct addresses");

    // Without an active ImGui context, setters are safe no-ops and getters return defaults
    require(ImGui::GetCurrentContext() == nullptr, "Expected no active ImGuiContext");
    Typo::setBaseSize(18.0f);
    require(Typo::getBaseSize() == Typo::DEFAULT_BASE_SIZE &&
                Typo::getSize(Typo::Role::Small) == 13.0f &&
                Typo::getSize(Typo::Role::Body) == 15.0f &&
                Typo::getSize(Typo::Role::Title) == 17.0f &&
                Typo::getBoldFont() == nullptr,
            "Typography without ImGuiContext must safely fall back to defaults");
    Ui::SetSamplerCallbacks({.set_nearest = dummyNearestA, .reset_render_state = dummyResetA});
    require(Ui::GetSamplerCallbacks().set_nearest == nullptr &&
                Ui::GetSamplerCallbacks().reset_render_state == nullptr,
            "SetSamplerCallbacks without ImGuiContext must be a safe no-op");

    struct ScopedTestImGuiCtx {
        Ui::ImGuiContextData data{};
        ImGuiContext* prev = nullptr;
        ImGuiContext* ctx = nullptr;
        bool attached = false;
        explicit ScopedTestImGuiCtx(bool attach_data) {
            prev = ImGui::GetCurrentContext();
            ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            if (attach_data) {
                attached = Ui::attachImGuiContextData(&data);
            }
        }
        ~ScopedTestImGuiCtx() {
            if (ctx) {
                ImGui::SetCurrentContext(ctx);
                if (attached) {
                    (void)Ui::detachImGuiContextData(&data);
                }
                ImGui::DestroyContext(ctx);
            }
            ImGui::SetCurrentContext(prev);
        }
    };

    {
        ScopedTestImGuiCtx outer(true);
        require(outer.attached, "attachImGuiContextData failed on outer context");
        ImGuiIO& ioA = ImGui::GetIO();
        ioA.IniFilename = nullptr;
        ioA.DisplaySize = ImVec2(640.0f, 480.0f);
        ioA.DeltaTime = 1.0f / 60.0f;
        ImFont* regFontA = ioA.Fonts->AddFontDefault();
        ImFont* boldFontA = ioA.Fonts->AddFontDefault();
        ioA.FontDefault = regFontA;
        unsigned char* pixels = nullptr;
        int w = 0, h = 0;
        ioA.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

        Typo::setBaseSize(16.0f);
        require(Typo::getBaseSize() == 16.0f && Typo::getSize(Typo::Role::Small) == 14.0f &&
                    Typo::getSize(Typo::Role::Body) == 16.0f && Typo::getSize(Typo::Role::Title) == 18.0f,
                "Typography role math mismatch at base 16");

        Typo::setBaseSize(4.0f);
        require(Typo::getBaseSize() == 12.0f && Typo::getSize(Typo::Role::Small) == 10.0f &&
                    Typo::getSize(Typo::Role::Body) == 12.0f && Typo::getSize(Typo::Role::Title) == 14.0f,
                "Typography min-clamped role math mismatch");

        Typo::setBaseSize(30.0f);
        require(Typo::getBaseSize() == 20.0f && Typo::getSize(Typo::Role::Small) == 18.0f &&
                    Typo::getSize(Typo::Role::Body) == 20.0f && Typo::getSize(Typo::Role::Title) == 22.0f,
                "Typography max-clamped role math mismatch");

        Typo::setBaseSize(17.0f);
        require(ImGui::GetStyle().FontSizeBase == 17.0f &&
                    ImGui::GetStyle()._NextFrameFontSizeBase == 17.0f,
                "Typography::setBaseSize must sync ImGuiStyle FontSizeBase and _NextFrameFontSizeBase");

        Typo::setBoldFont(boldFontA);
        require(Typo::getBoldFont() == boldFontA, "Typography::setBoldFont mismatch on outer context");

        Ui::SetSamplerCallbacks({.set_nearest = dummyNearestA, .reset_render_state = dummyResetA});
        require(Ui::GetSamplerCallbacks().set_nearest == dummyNearestA &&
                    Ui::GetSamplerCallbacks().reset_render_state == dummyResetA,
                "SetSamplerCallbacks mismatch on outer context");

        // Second ImGui context must have completely isolated Typography & SamplerCallbacks
        {
            ScopedTestImGuiCtx inner(true);
            require(inner.attached, "attachImGuiContextData failed on inner context");
            require(Typo::getBaseSize() == Typo::DEFAULT_BASE_SIZE &&
                        Typo::getBoldFont() == nullptr &&
                        Ui::GetSamplerCallbacks().set_nearest == nullptr &&
                        Ui::GetSamplerCallbacks().reset_render_state == nullptr,
                    "Inner ImGuiContext must not inherit outer Typography or SamplerCallbacks");

            ImFont* boldFontB = ImGui::GetIO().Fonts->AddFontDefault();
            Typo::setBaseSize(13.0f);
            Typo::setBoldFont(boldFontB);
            Ui::SetSamplerCallbacks({.set_nearest = dummyNearestB, .reset_render_state = dummyResetB});
            require(Typo::getBaseSize() == 13.0f && Typo::getBoldFont() == boldFontB &&
                        Ui::GetSamplerCallbacks().set_nearest == dummyNearestB,
                    "Inner ImGuiContext state mutation failed");
        }

        require(Typo::getBaseSize() == 17.0f && Typo::getBoldFont() == boldFontA &&
                    Ui::GetSamplerCallbacks().set_nearest == dummyNearestA &&
                    Ui::GetSamplerCallbacks().reset_render_state == dummyResetA,
                "Inner ImGuiContext mutations must not leak into outer context");

        // addImageNearest emits per-context set_nearest and reset_render_state callbacks
        ImGui::NewFrame();
        ImDrawList dl(ImGui::GetDrawListSharedData());
        dl._ResetForNewFrame();
        dl.PushTexture(ioA.Fonts->TexRef);
        dl.PushClipRectFullScreen();
        Ui::addImageNearest(&dl, MapEditor::Core::TextureHandle::fromUint(42u),
                            ImVec2(0.0f, 0.0f), ImVec2(32.0f, 32.0f));
        bool sawNearest = false;
        bool sawReset = false;
        for (int i = 0; i < dl.CmdBuffer.Size; ++i) {
            if (dl.CmdBuffer[i].UserCallback == dummyNearestA) sawNearest = true;
            if (dl.CmdBuffer[i].UserCallback == dummyResetA) sawReset = true;
        }
        ImGui::EndFrame();
        require(sawNearest && sawReset,
                "addImageNearest must emit active context SamplerCallbacks onto ImDrawList");
    }

    // Raw ImGuiContext without ImGuiContextData: setBaseSize still syncs ImGuiStyle safely
    {
        ScopedTestImGuiCtx raw(false);
        Typo::setBaseSize(18.0f);
        require(ImGui::GetStyle().FontSizeBase == 18.0f &&
                    ImGui::GetStyle()._NextFrameFontSizeBase == 18.0f &&
                    Typo::getBaseSize() == Typo::DEFAULT_BASE_SIZE,
                "Unattached ImGuiContext must sync style and fall back to DEFAULT_BASE_SIZE");
    }

    require(Typo::getBaseSize() == Typo::DEFAULT_BASE_SIZE &&
                Typo::getBoldFont() == nullptr &&
                Ui::GetSamplerCallbacks().set_nearest == nullptr,
            "State must cleanly reset to defaults after all ImGui contexts are destroyed");
}

} // namespace RemediationCoreTests
