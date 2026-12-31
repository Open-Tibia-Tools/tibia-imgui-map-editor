#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/IFileDialogService.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Platform/SdlFileDialogService.h"
#include "Platform/SdlSystemLauncher.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

namespace {

namespace fs = std::filesystem;
using MapEditor::AppLogic::MapOperationHandler;
using MapEditor::AppLogic::MapTabManager;
using MapEditor::Brushes::BrushRegistry;
using MapEditor::Core::FileDialogOutcome;
using MapEditor::Core::ScopedOwnerToken;
using MapEditor::Core::FileDialogResult;
using MapEditor::Core::ScopedOwner;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::OtbmVersion;
using MapEditor::Domain::ServerFamily;
using MapEditor::Platform::SdlFileDialogService;
using MapEditor::Platform::SdlSystemLauncher;
using MapEditor::Services::ClientVersionRegistry;
using MapEditor::Services::ConfigService;
using MapEditor::Services::RecentLocationsService;
using MapEditor::Services::TilesetService;
using MapEditor::Services::ViewSettings;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

struct TempPlatformPaths final : MapEditor::Core::IPlatformPaths {
    fs::path base_dir;
    fs::path pref_dir;
    TempPlatformPaths(fs::path base, fs::path pref)
        : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
    fs::path getBaseDir() const override { return base_dir; }
    fs::path getPrefDir() const override { return pref_dir; }
};

void testFilterNormalization() {
    require(SdlFileDialogService::normalizeFilterPattern("otbm,map") == "otbm;map",
            "Comma-delimited filter must normalize to semicolon-delimited");
    require(SdlFileDialogService::normalizeFilterPattern("*.otbm; *.map") == "otbm;map",
            "Leading *. and whitespace must be stripped");
    require(SdlFileDialogService::normalizeFilterPattern(".otb, .srv") == "otb;srv",
            "Leading dots must be stripped");
    require(SdlFileDialogService::normalizeFilterPattern("*") == "*",
            "Wildcard must remain *");
    require(SdlFileDialogService::normalizeFilterPattern("*.*") == "*",
            "*.* must normalize to *");
    require(SdlFileDialogService::normalizeFilterPattern("") == "*",
            "Empty pattern must fall back to *");
}

void testDefaultLocationFormatting() {
    const std::string empty_dir =
        SdlFileDialogService::formatDefaultDirectoryLocation({});
    require(empty_dir.empty(), "Empty dir must yield empty string");

    const std::string dir_no_slash =
        SdlFileDialogService::formatDefaultDirectoryLocation(
            MapEditor::Utils::toUtf8Path("/tmp/maps"));
    require(!dir_no_slash.empty() &&
                (dir_no_slash.back() == '/' || dir_no_slash.back() == '\\'),
            "default_directory must end with a path separator");

    const std::string save_name_only =
        SdlFileDialogService::formatDefaultSaveLocation({}, "untitled.otbm");
#ifdef _WIN32
    require(save_name_only == ".\\untitled.otbm",
            "Save with filename only must prefix '.\\\\' on Windows");
#else
    require(save_name_only == "./untitled.otbm",
            "Save with filename only must prefix './' on POSIX");
#endif
    require(SdlFileDialogService::sanitizeDefaultFilename("CON.otbm") == "_CON.otbm" &&
                SdlFileDialogService::sanitizeDefaultFilename("nul.xml") == "_nul.xml" &&
                SdlFileDialogService::sanitizeDefaultFilename("COM1") == "_COM1",
            "Windows reserved device stems must be prefixed in sanitizeDefaultFilename");

    const std::string save_dir_and_name =
        SdlFileDialogService::formatDefaultSaveLocation(
            MapEditor::Utils::toUtf8Path("/tmp/maps"), "world.otbm");
    require(!save_dir_and_name.empty() &&
                save_dir_and_name.back() != '/' &&
                save_dir_and_name.back() != '\\',
            "Save file location must not end with path separator");

    const std::string save_dir_only =
        SdlFileDialogService::formatDefaultSaveLocation(
            MapEditor::Utils::toUtf8Path("/tmp/maps"), "");
    require(!save_dir_only.empty() &&
                (save_dir_only.back() == '/' || save_dir_only.back() == '\\'),
            "Save with directory only must end with path separator");
}

void testSdlCallbackParsing() {
    {
        const auto err = SdlFileDialogService::parseSdlCallbackResult(nullptr, "Portal failed");
        require(err.outcome == FileDialogOutcome::Error && err.error == "Portal failed",
                "Null filelist must map to Error with SDL error text");
    }
    {
        const char* const empty_list[] = {nullptr};
        const auto cancelled = SdlFileDialogService::parseSdlCallbackResult(empty_list, nullptr);
        require(cancelled.outcome == FileDialogOutcome::Cancelled && cancelled.paths.empty(),
                "Empty filelist must map to Cancelled");
    }
    {
        const char* const files[] = {
            "/tmp/map_\xC3\xA4\xC3\xB6.otbm",
            "/tmp/second.otbm",
            nullptr
        };
        const auto sel = SdlFileDialogService::parseSdlCallbackResult(files, nullptr);
        require(sel.outcome == FileDialogOutcome::Selected && sel.paths.size() == 2u,
                "Non-empty filelist must map to Selected");
        require(MapEditor::Utils::fromUtf8Path(sel.firstPath()) ==
                    "/tmp/map_\xC3\xA4\xC3\xB6.otbm",
                "UTF-8 path must round-trip cleanly");
    }
}

void testWorkerEnqueueDrainAndCancellation() {
    SdlFileDialogService svc;

    // 1. Live owner across worker thread -> main thread drain
    {
        ScopedOwner owner;
        std::atomic<bool> callback_ran{false};
        fs::path received_path;

        std::jthread worker([&]() {
            const char* const files[] = {"/maps/test_utf8_\xC3\xA9.otbm", nullptr};
            svc.deliverDialogResult(
                owner.token(),
                [&](const FileDialogResult& r) {
                    callback_ran.store(true);
                    if (r.isSelected()) {
                        received_path = r.firstPath();
                    }
                },
                files);
        });
        worker.join();

        require(!callback_ran.load(),
                "Callback must NOT execute on worker thread before drain");
        svc.drainMainThreadCallbacks();
        require(callback_ran.load(),
                "Callback must execute on main thread during drain");
        require(MapEditor::Utils::fromUtf8Path(received_path) ==
                    "/maps/test_utf8_\xC3\xA9.otbm",
                "Received path must match worker-enqueued UTF-8 path");
    }

    // 2. Owner destroyed before drain -> callback dropped (no UAF)
    {
        bool destroyed_owner_callback_ran = false;
        {
            ScopedOwner ephemeral_owner;
            const char* const files[] = {"/maps/late.otbm", nullptr};
            svc.deliverDialogResult(
                ephemeral_owner.token(),
                [&](const FileDialogResult&) { destroyed_owner_callback_ran = true; },
                files);
        }
        svc.drainMainThreadCallbacks();
        require(!destroyed_owner_callback_ran,
                "Callback must be dropped when ScopedOwner is destroyed");
    }

    // 3. cancelPending() invalidates prior tokens, keeps future tokens valid
    {
        ScopedOwner owner;
        bool stale_ran = false;
        bool fresh_ran = false;

        const char* const stale_files[] = {"/maps/stale.otbm", nullptr};
        svc.deliverDialogResult(
            owner.token(),
            [&](const FileDialogResult&) { stale_ran = true; },
            stale_files);

        owner.cancelPending();

        const char* const cancelled_files[] = {nullptr};
        svc.deliverDialogResult(
            owner.token(),
            [&](const FileDialogResult& r) {
                fresh_ran = (r.outcome == FileDialogOutcome::Cancelled);
            },
            cancelled_files);

        svc.drainMainThreadCallbacks();
        require(!stale_ran, "cancelPending() must drop stale token callbacks");
        require(fresh_ran, "Token issued after cancelPending() must remain valid");
    }
}

void testSystemLauncherUri() {
    const std::string space_uri = SdlSystemLauncher::buildFileUri(
        MapEditor::Utils::toUtf8Path("/tmp/folder with spaces/hash#1?q=1%25"));
    require(space_uri.starts_with("file:///"),
            "File URI must start with file:///");
    require(space_uri.find("%20") != std::string::npos &&
                space_uri.find("%23") != std::string::npos &&
                space_uri.find("%3F") != std::string::npos &&
                space_uri.find("%25") != std::string::npos,
            "File URI must percent-encode spaces, #, ?, and %");

    SdlSystemLauncher launcher;
    require(!launcher.openDirectory(
                MapEditor::Utils::toUtf8Path("/nonexistent_tme_dir_123456")),
            "openDirectory must return false for non-existent folder");
}

void testSequentialSaveAllModifiedAsync() {
    TestHarness::ScopedTempDir tmp("tme_file_dialog_save_all");
    TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
    MapEditor::Services::StoragePaths storage_paths(&platform_paths);
    ConfigService config;
    config.setConfigPath(tmp.path / "config.toml");
    ClientVersionRegistry versions(storage_paths);
    RecentLocationsService recent;
    ViewSettings view_settings;
    MapTabManager tabs;
    BrushRegistry brushes;
    TilesetService tilesets(brushes);

    MapEditor::AppLogic::OperationCoordinator op_coord;
    MapOperationHandler ops(config, versions, recent, tabs,
                            brushes, tilesets, op_coord);
    MapEditor::TestSupport::MockFileDialogService mock_dialogs(
        MapEditor::TestSupport::MockFileDialogService::DispatchMode::ManualResolve);
    ops.setFileDialogService(&mock_dialogs);

    bool got_result = false;
    bool all_saved = true;
    bool closed_save_ok = true;
    bool closed_save_called = false;

    auto drainOps = [&]() {
        for (int i = 0; i < 3000 && op_coord.isRunning(); ++i) {
            op_coord.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        require(!op_coord.isRunning(), "OperationCoordinator failed to finish");
    };

    auto makeTestMap = [](const std::string& name, const fs::path& file_path) {
        auto m = std::make_unique<ChunkedMap>();
        m->createNew(64, 64, 1098,
                     MapEditor::Domain::toRawOtbmVersion(OtbmVersion::V3), 3, 57);
        m->setName(name);
        if (!file_path.empty()) {
            m->setFilename(MapEditor::Utils::fromUtf8Path(file_path));
        }
        m->setFormatProfile(
            MapEditor::Domain::resolveDefaultProfileForFamily(ServerFamily::Tfs));
        return m;
    };

    const fs::path map0_path = tmp.path / "named.otbm";
    tabs.openMap(makeTestMap("Named", map0_path), map0_path);
    tabs.getSession(0)->setModified(true);

    tabs.openMap(makeTestMap("Untitled", {}), {});
    tabs.getSession(1)->setModified(true);

    // 1. Named tab saves directly; untitled tab prompts Save dialog -> Cancel reports false
    got_result = false;
    all_saved = false;
    ops.saveSessionAsync(tabs.getSession(0)->getID(), [&](bool ok) {
        got_result = true;
        all_saved = ok;
    });
    drainOps();
    require(got_result && all_saved && fs::exists(map0_path) &&
                !tabs.getSession(0)->isModified(),
            "Named modified tab must save directly via saveSessionAsync");

    got_result = false;
    all_saved = true;
    ops.saveSessionAsync(tabs.getSession(1)->getID(), [&](bool ok) {
        got_result = true;
        all_saved = ok;
    });
    require(!got_result && mock_dialogs.pending_saves.size() == 1u,
            "Untitled modified tab must await async Save dialog");

    mock_dialogs.resolveNextSave(FileDialogResult{FileDialogOutcome::Cancelled, {}, {}});
    require(got_result && !all_saved && tabs.getSession(1)->isModified(),
            "Cancelling Save dialog for untitled tab must report failure and keep modified");

    // 2. Picking a path saves untitled tab and clears modified flag
    got_result = false;
    all_saved = false;
    ops.saveSessionAsync(tabs.getSession(1)->getID(), [&](bool ok) {
        got_result = true;
        all_saved = ok;
    });
    require(!got_result && mock_dialogs.pending_saves.size() == 1u,
            "Second save must prompt for untitled tab again");

    const fs::path map1_path = tmp.path / "saved_untitled.otbm";
    mock_dialogs.resolveNextSave(
        FileDialogResult{FileDialogOutcome::Selected, {map1_path}, {}});
    drainOps();
    require(got_result && all_saved && fs::exists(map1_path) &&
                !tabs.getSession(1)->isModified(),
            "Selecting path for untitled tab must save and clear modified state");

    // 3. Closing session before async Save dialog completes is safe (no UAF)
    tabs.openMap(makeTestMap("Closing", {}), {});
    tabs.getSession(2)->setModified(true);
    const auto sid2 = tabs.getSession(2)->getID();

    closed_save_ok = true;
    closed_save_called = false;
    ops.saveSessionAsync(sid2, [&](bool ok) {
        closed_save_called = true;
        closed_save_ok = ok;
    });
    MapEditor::AppLogic::SessionLifecycleManager lifecycle;
    MapEditor::Rendering::RenderingManager rendering_manager;
    lifecycle.requestCloseTab(2);
    require(lifecycle.extractDeferredSessions(tabs),
            "Expected deferred extraction of tab 2");
    lifecycle.destroyPendingSessions(rendering_manager);
    mock_dialogs.resolveNextSave(
        FileDialogResult{FileDialogOutcome::Selected, {tmp.path / "ghost.otbm"}, {}});
    drainOps();
    require(closed_save_called && !closed_save_ok,
            "Async save callback for closed SessionID must safely fail without writing");
    require(!fs::exists(tmp.path / "ghost.otbm"),
            "Closed session must not write file on late dialog completion");
}

void testPolishUtf8DiacriticsRoundTripAndQueueSafety() {
    // Exact UTF-8 bytes for "zażółć gęślą jaźń" and "Mapa_Żółć_Ćma.otbm"
    const std::string polish_dir_utf8 =
        "za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 g\xC4\x99\xC5\x9Bl\xC4\x85 ja\xC5\xBA\xC5\x84";
    const std::string polish_file_utf8 =
        "Mapa_\xC5\xBB\xC3\xB3\xC5\x82\xC4\x87_\xC4\x86ma.otbm";

    const fs::path polish_dir = MapEditor::Utils::toUtf8Path(polish_dir_utf8);
    const fs::path polish_file = MapEditor::Utils::toUtf8Path(polish_file_utf8);
    const fs::path polish_rel = polish_dir / polish_file;

    require(MapEditor::Utils::fromUtf8Path(polish_dir) == polish_dir_utf8,
            "Polish directory UTF-8 round-trip failed");
    require(MapEditor::Utils::fromUtf8Path(polish_file) == polish_file_utf8,
            "Polish filename UTF-8 round-trip failed");
    require(MapEditor::Utils::toGenericUtf8Path(polish_rel) ==
                polish_dir_utf8 + "/" + polish_file_utf8,
            "Generic UTF-8 path round-trip failed");

    const std::u8string u8_file = polish_file.u8string();
    require(u8_file.size() == polish_file_utf8.size(),
            "u8string byte length mismatch for Polish filename");
    for (size_t i = 0; i < u8_file.size(); ++i) {
        require(static_cast<char>(u8_file[i]) == polish_file_utf8[i],
                "Lossy u8string conversion on Polish filename");
    }

    const fs::path suffixed = MapEditor::Utils::appendUtf8Suffix(
        polish_dir / MapEditor::Utils::toUtf8Path("Mapa_\xC5\xBB\xC3\xB3\xC5\x82\xC4\x87"),
        "_\xC4\x86ma.otbm");
    require(MapEditor::Utils::fromUtf8Path(suffixed.filename()) == polish_file_utf8,
            "appendUtf8Suffix must preserve Polish UTF-8 bytes");

    // Verify default location formatting & filter normalization with Polish paths
    require(SdlFileDialogService::normalizeFilterPattern(" *.otbm , .otgz ; *.xml ") ==
                "otbm;otgz;xml",
            "Mixed delimiter filter normalization mismatch");

    TestHarness::ScopedTempDir tmp("tme_polish_utf8_dialog");
    const fs::path disk_dir = tmp.path / polish_dir;
    fs::create_directories(disk_dir);
    const fs::path disk_file = disk_dir / polish_file;
    {
        std::ofstream out(disk_file, std::ios::binary);
        require(out.is_open(), "Failed to create Polish UTF-8 test file on disk");
        out << "otbm";
    }
    require(fs::exists(disk_file), "Polish UTF-8 file must exist on disk");

    const std::string formatted_dir =
        SdlFileDialogService::formatDefaultDirectoryLocation(disk_dir);
    require(!formatted_dir.empty() &&
                (formatted_dir.back() == '/' || formatted_dir.back() == '\\'),
            "Formatted Polish default_directory must end with separator");
    require(MapEditor::Utils::toUtf8Path(formatted_dir).lexically_normal() ==
                (disk_dir / "").lexically_normal(),
            "Formatted Polish default_directory must round-trip losslessly");

    const std::string formatted_save =
        SdlFileDialogService::formatDefaultSaveLocation(disk_dir, polish_file_utf8);
    require(!formatted_save.empty() &&
                formatted_save.back() != '/' && formatted_save.back() != '\\',
            "Formatted Polish save location must not end with separator");
    require(MapEditor::Utils::toUtf8Path(formatted_save) == disk_file.lexically_normal(),
            "Formatted Polish save location must match disk path");

    // SDL callback parsing with Polish UTF-8 path
    const std::string disk_file_utf8 = MapEditor::Utils::fromUtf8Path(disk_file);
    const char* const sdl_files[] = {disk_file_utf8.c_str(), nullptr};
    const auto parsed = SdlFileDialogService::parseSdlCallbackResult(sdl_files, nullptr);
    require(parsed.outcome == FileDialogOutcome::Selected && parsed.paths.size() == 1u,
            "parseSdlCallbackResult must select Polish UTF-8 path");
    require(parsed.firstPath() == disk_file &&
                MapEditor::Utils::fromUtf8Path(parsed.firstPath()) == disk_file_utf8,
            "parseSdlCallbackResult must preserve Polish UTF-8 path losslessly");

    // Queue & null/empty parent safety without a bound SdlWindow
    SdlFileDialogService svc; // window_ == nullptr
    svc.drainMainThreadCallbacks(); // empty queue noop

    // Empty/expired owner & null callbacks must safely noop
    svc.showOpenFileDialog({}, ScopedOwnerToken{}, {});
    svc.showSaveFileDialog({}, ScopedOwnerToken{}, {});
    svc.showOpenFolderDialog({}, ScopedOwnerToken{}, {});

    bool expired_owner_called = false;
    svc.deliverDialogResult(
        ScopedOwnerToken{},
        [&](const FileDialogResult&) { expired_owner_called = true; },
        sdl_files);

    ScopedOwner live_owner;
    svc.deliverDialogResult(live_owner.token(), {}, sdl_files); // null callback

    bool valid_called = false;
    fs::path drained_path;
    svc.deliverDialogResult(
        live_owner.token(),
        [&](const FileDialogResult& r) {
            valid_called = r.isSelected();
            if (r.isSelected()) {
                drained_path = r.firstPath();
            }
        },
        sdl_files);

    svc.drainMainThreadCallbacks();
    require(!expired_owner_called,
            "Expired/empty ScopedOwnerToken callback must be dropped");
    require(valid_called && drained_path == disk_file &&
                MapEditor::Utils::fromUtf8Path(drained_path) == disk_file_utf8,
            "Live owner must receive lossless Polish UTF-8 path on drain");
}

#ifdef _WIN32
struct ComReleaser {
    void operator()(IUnknown* ptr) const noexcept {
        if (ptr != nullptr) {
            ptr->Release();
        }
    }
};

struct CoTaskMemDeleter {
    void operator()(PWSTR ptr) const noexcept {
        if (ptr != nullptr) {
            CoTaskMemFree(ptr);
        }
    }
};

template <typename T>
using ComPtr = std::unique_ptr<T, ComReleaser>;
#endif

void testNonExistentDirWalkupAndSemicolonFilenameSanitization() {
    TestHarness::ScopedTempDir tmp("tme_dialog_walkup_ptbr");
    const std::string pt_dir_utf8 =
        "pasta;teste_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9\xC3\xB3\xC3\xAA";
    const std::string pt_file_utf8 =
        "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito.otbm";

    const fs::path existing_dir = tmp.path / MapEditor::Utils::toUtf8Path(pt_dir_utf8);
    fs::create_directories(existing_dir);

    // 1. Non-existent nested child walks upward to nearest existing ';' + UTF-8 dir
    const fs::path nested_missing = existing_dir /
        MapEditor::Utils::toUtf8Path("inexistente;1") /
        MapEditor::Utils::toUtf8Path("profundo;2");
    const std::string walked_dir =
        SdlFileDialogService::formatDefaultDirectoryLocation(nested_missing);
    require(!walked_dir.empty() &&
                (walked_dir.back() == '/' || walked_dir.back() == '\\'),
            "Walked-up directory must end with a path separator");
    require(MapEditor::Utils::equalsPathIgnoreCase(
                MapEditor::Utils::toUtf8Path(walked_dir), existing_dir),
            "formatDefaultDirectoryLocation must walk up to nearest existing directory");

    // 2. Passing an existing regular file walks up to its parent directory
    const fs::path regular_file = existing_dir / MapEditor::Utils::toUtf8Path(pt_file_utf8);
    {
        std::ofstream out(regular_file, std::ios::binary);
        out << "test";
    }
    const std::string file_parent =
        SdlFileDialogService::formatDefaultDirectoryLocation(regular_file);
    require(MapEditor::Utils::equalsPathIgnoreCase(
                MapEditor::Utils::toUtf8Path(file_parent), existing_dir),
            "Regular file passed as default_directory must resolve to parent directory");

    // 3. Completely non-existent relative directory returns empty (passes nullptr to SDL3)
    const std::string nonexistent_rel =
        SdlFileDialogService::formatDefaultDirectoryLocation(
            MapEditor::Utils::toUtf8Path("tme_nonexistent_rel_dir_999/sub"));
    require(nonexistent_rel.empty(),
            "Completely non-existent relative path must yield empty string (nullptr)");

    // 4. sanitizeDefaultFilename preserves ';' + UTF-8 while stripping OS-illegal & control chars
    require(SdlFileDialogService::sanitizeDefaultFilename(pt_file_utf8) == pt_file_utf8,
            "sanitizeDefaultFilename must preserve ';' and Portuguese UTF-8");
    require(SdlFileDialogService::sanitizeDefaultFilename(
                "a<b>c:d\"e/f\\g|h?i*j\x01\x1Fk;a\xC3\xA7\xC3\xA3o.otbm") ==
                "abcdefghijk;a\xC3\xA7\xC3\xA3o.otbm",
            "sanitizeDefaultFilename must strip only OS-illegal and control chars");

    // 5. formatDefaultSaveLocation walks up non-existent dir AND preserves ';' + UTF-8 filename
    const std::string save_loc = SdlFileDialogService::formatDefaultSaveLocation(
        nested_missing, "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito:bad?.otbm");
    const fs::path expected_save = existing_dir /
        MapEditor::Utils::toUtf8Path("mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito" "bad.otbm");
    require(MapEditor::Utils::equalsPathIgnoreCase(
                MapEditor::Utils::toUtf8Path(save_loc), expected_save),
            "formatDefaultSaveLocation must walk up dir and sanitize only OS-illegal chars");

#ifdef _WIN32
    // 6. Headless empirical Windows Shell COM probe (no UI shown; matches SDL 3.4.14 API path):
    //    verifies SHCreateItemFromParsingName + IFileSaveDialog::SetFolder + SetFileName
    //    with ';' + Portuguese diacritics and confirms non-existent dir failure.
    struct CoInitGuard {
        bool active = false;
        CoInitGuard() {
            const HRESULT hr = CoInitializeEx(
                nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            active = SUCCEEDED(hr);
        }
        ~CoInitGuard() {
            if (active) {
                CoUninitialize();
            }
        }
    } co_guard;

    IShellItem* raw_existing = nullptr;
    const HRESULT hr_existing = SHCreateItemFromParsingName(
        existing_dir.c_str(), nullptr, IID_PPV_ARGS(&raw_existing));
    ComPtr<IShellItem> existing_item(raw_existing);
    require(SUCCEEDED(hr_existing) && existing_item != nullptr,
            "SHCreateItemFromParsingName must succeed for existing ';' + UTF-8 dir");

    IShellItem* raw_missing = nullptr;
    const HRESULT hr_missing = SHCreateItemFromParsingName(
        nested_missing.c_str(), nullptr, IID_PPV_ARGS(&raw_missing));
    ComPtr<IShellItem> missing_item(raw_missing);
    require(FAILED(hr_missing),
            "SHCreateItemFromParsingName fails on non-existent dir (requires parent walk-up)");

    IFileSaveDialog* raw_dialog = nullptr;
    const HRESULT hr_dlg = CoCreateInstance(
        CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw_dialog));
    ComPtr<IFileSaveDialog> save_dialog(raw_dialog);
    require(SUCCEEDED(hr_dlg) && save_dialog != nullptr,
            "CoCreateInstance(CLSID_FileSaveDialog) must succeed on Windows desktop");

    const HRESULT hr_folder = save_dialog->SetFolder(existing_item.get());
    const fs::path wide_name = MapEditor::Utils::toUtf8Path(pt_file_utf8);
    const HRESULT hr_set = save_dialog->SetFileName(wide_name.c_str());
    PWSTR raw_retrieved = nullptr;
    const HRESULT hr_get = save_dialog->GetFileName(&raw_retrieved);
    std::unique_ptr<wchar_t, CoTaskMemDeleter> retrieved(raw_retrieved);
    require(SUCCEEDED(hr_folder), "IFileSaveDialog::SetFolder failed for ';' + UTF-8 dir");
    require(SUCCEEDED(hr_set), "IFileSaveDialog::SetFileName failed for ';' + UTF-8 name");
    require(SUCCEEDED(hr_get) && retrieved != nullptr &&
                std::wstring(retrieved.get()) == wide_name.native(),
            "IFileSaveDialog::GetFileName did not preserve ';' + UTF-8 filename");
#endif
}

void testRelativeDirAbsoluteDotFilenameAndSystemLauncherFileGuard() {
    TestHarness::ScopedTempDir tmp("tme_dialog_rel_abs_f04");
    const fs::path rel_subdir = tmp.path / "rel_exports";
    fs::create_directories(rel_subdir);
    const fs::path regular_file = rel_subdir / "probe.txt";
    {
        std::ofstream out(regular_file, std::ios::binary);
        out << "not a directory";
    }

    // 1. Existing relative dir must resolve to an absolute path (F-04)
    {
        struct CwdGuard {
            fs::path prev;
            explicit CwdGuard(const fs::path& next) {
                std::error_code ec;
                prev = fs::current_path(ec);
                if (!ec) {
                    fs::current_path(next, ec);
                }
            }
            ~CwdGuard() {
                if (!prev.empty()) {
                    std::error_code ec;
                    fs::current_path(prev, ec);
                }
            }
        } cwd_guard(tmp.path);

        const std::string formatted_dir =
            SdlFileDialogService::formatDefaultDirectoryLocation(
                MapEditor::Utils::toUtf8Path("rel_exports"));
        const fs::path parsed_dir = MapEditor::Utils::toUtf8Path(formatted_dir);
        require(!formatted_dir.empty() && parsed_dir.is_absolute() &&
                    (formatted_dir.back() == '/' || formatted_dir.back() == '\\') &&
                    MapEditor::Utils::equalsPathIgnoreCase(parsed_dir, rel_subdir),
                "Existing relative default_directory must resolve to absolute path");

        const std::string formatted_save =
            SdlFileDialogService::formatDefaultSaveLocation(
                MapEditor::Utils::toUtf8Path("rel_exports"), "world.otbm");
        const fs::path parsed_save = MapEditor::Utils::toUtf8Path(formatted_save);
        require(!formatted_save.empty() && parsed_save.is_absolute() &&
                    MapEditor::Utils::equalsPathIgnoreCase(
                        parsed_save, rel_subdir / "world.otbm"),
                "Existing relative save directory must resolve to absolute path");
    }

    // 2. sanitizeDefaultFilename rejects '.', '..', and trims trailing dots/spaces (F-04)
    require(SdlFileDialogService::sanitizeDefaultFilename(".").empty(),
            "sanitizeDefaultFilename must reject '.'");
    require(SdlFileDialogService::sanitizeDefaultFilename("..").empty(),
            "sanitizeDefaultFilename must reject '..'");
    require(SdlFileDialogService::sanitizeDefaultFilename("..  ").empty(),
            "sanitizeDefaultFilename must reject '..  '");
    require(SdlFileDialogService::sanitizeDefaultFilename("map..  ") == "map",
            "sanitizeDefaultFilename must trim trailing dots and spaces");

    const std::string save_dotdot =
        SdlFileDialogService::formatDefaultSaveLocation(rel_subdir, "..");
    const std::string dir_only =
        SdlFileDialogService::formatDefaultDirectoryLocation(rel_subdir);
    require(save_dotdot == dir_only,
            "formatDefaultSaveLocation with '..' must stay in directory, not climb to parent");

    // 3. SdlSystemLauncher::openDirectory rejects regular files (F-07)
    SdlSystemLauncher launcher;
    require(!launcher.openDirectory(regular_file),
            "SdlSystemLauncher::openDirectory must refuse non-directory regular files");
}

} // namespace

int main() {
    testFilterNormalization();
    testDefaultLocationFormatting();
    testSdlCallbackParsing();
    testWorkerEnqueueDrainAndCancellation();
    testSystemLauncherUri();
    testSequentialSaveAllModifiedAsync();
    testPolishUtf8DiacriticsRoundTripAndQueueSafety();
    testNonExistentDirWalkupAndSemicolonFilenameSanitization();
    testRelativeDirAbsoluteDotFilenameAndSystemLauncherFileGuard();
    std::cout << "FileDialogServiceTests: all checks passed.\n";
    return 0;
}
