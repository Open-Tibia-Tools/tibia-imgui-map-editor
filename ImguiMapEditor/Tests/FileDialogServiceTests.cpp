#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/IFileDialogService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Platform/SdlFileDialogService.h"
#include "Platform/SdlSystemLauncher.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Utils/PathUtf8.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using MapEditor::AppLogic::MapOperationHandler;
using MapEditor::AppLogic::MapTabManager;
using MapEditor::Brushes::BrushRegistry;
using MapEditor::Core::FileDialogOutcome;
using MapEditor::Core::FileDialogOwnerToken;
using MapEditor::Core::FileDialogResult;
using MapEditor::Core::IFileDialogService;
using MapEditor::Core::OpenFileDialogOptions;
using MapEditor::Core::OpenFolderDialogOptions;
using MapEditor::Core::SaveFileDialogOptions;
using MapEditor::Core::ScopedFileDialogOwner;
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

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* name)
        : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

class MockFileDialogService final : public IFileDialogService {
public:
    struct PendingSave {
        SaveFileDialogOptions options;
        FileDialogOwnerToken owner;
        Callback callback;
    };

    void showOpenFileDialog(const OpenFileDialogOptions&,
                            FileDialogOwnerToken,
                            Callback) override {}

    void showSaveFileDialog(const SaveFileDialogOptions& options,
                            FileDialogOwnerToken owner,
                            Callback callback) override {
        pending_saves.push_back(PendingSave{options, std::move(owner), std::move(callback)});
    }

    void showOpenFolderDialog(const OpenFolderDialogOptions&,
                              FileDialogOwnerToken,
                              Callback) override {}

    void drainMainThreadCallbacks() override {}

    void resolveNextSave(FileDialogResult result) {
        require(!pending_saves.empty(), "Expected a pending save dialog");
        auto req = std::move(pending_saves.front());
        pending_saves.erase(pending_saves.begin());
        if (req.owner.isAlive() && req.callback) {
            req.callback(result);
        }
    }

    std::vector<PendingSave> pending_saves;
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
        SdlFileDialogService::formatDefaultSaveLocation({}, "untitled.otbm", {});
    require(save_name_only == "untitled.otbm",
            "Save with filename only must not have trailing separator");

    const std::string save_dir_and_name =
        SdlFileDialogService::formatDefaultSaveLocation(
            MapEditor::Utils::toUtf8Path("/tmp/maps"), "world.otbm", {});
    require(!save_dir_and_name.empty() &&
                save_dir_and_name.back() != '/' &&
                save_dir_and_name.back() != '\\',
            "Save file location must not end with path separator");

    const std::string save_explicit_trailing =
        SdlFileDialogService::formatDefaultSaveLocation(
            {}, {}, MapEditor::Utils::toUtf8Path("/tmp/maps/world.otbm/"));
    require(!save_explicit_trailing.empty() &&
                save_explicit_trailing.back() != '/' &&
                save_explicit_trailing.back() != '\\',
            "Explicit save file path must strip trailing separator");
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
        ScopedFileDialogOwner owner;
        std::atomic<bool> callback_ran{false};
        fs::path received_path;

        std::thread worker([&]() {
            FileDialogResult res;
            res.outcome = FileDialogOutcome::Selected;
            res.paths.push_back(MapEditor::Utils::toUtf8Path("/maps/test_utf8_\xC3\xA9.otbm"));
            svc.enqueueResultForTest(
                owner.token(),
                [&](const FileDialogResult& r) {
                    callback_ran.store(true);
                    if (r.isSelected()) {
                        received_path = r.firstPath();
                    }
                },
                std::move(res));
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
            ScopedFileDialogOwner ephemeral_owner;
            FileDialogResult res;
            res.outcome = FileDialogOutcome::Selected;
            res.paths.push_back(MapEditor::Utils::toUtf8Path("/maps/late.otbm"));
            svc.enqueueResultForTest(
                ephemeral_owner.token(),
                [&](const FileDialogResult&) { destroyed_owner_callback_ran = true; },
                std::move(res));
        }
        svc.drainMainThreadCallbacks();
        require(!destroyed_owner_callback_ran,
                "Callback must be dropped when ScopedFileDialogOwner is destroyed");
    }

    // 3. cancelPending() invalidates prior tokens, keeps future tokens valid
    {
        ScopedFileDialogOwner owner;
        bool stale_ran = false;
        bool fresh_ran = false;

        FileDialogResult r1;
        r1.outcome = FileDialogOutcome::Selected;
        r1.paths.push_back(MapEditor::Utils::toUtf8Path("/maps/stale.otbm"));
        svc.enqueueResultForTest(
            owner.token(),
            [&](const FileDialogResult&) { stale_ran = true; },
            std::move(r1));

        owner.cancelPending();

        FileDialogResult r2;
        r2.outcome = FileDialogOutcome::Cancelled;
        svc.enqueueResultForTest(
            owner.token(),
            [&](const FileDialogResult& r) {
                fresh_ran = (r.outcome == FileDialogOutcome::Cancelled);
            },
            std::move(r2));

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
    TempDirGuard tmp("tme_file_dialog_save_all");
    ConfigService config;
    config.setConfigPath(tmp.path / "config.toml");
    ClientVersionRegistry versions;
    RecentLocationsService recent;
    ViewSettings view_settings;
    MapTabManager tabs;
    BrushRegistry brushes;
    TilesetService tilesets(brushes);

    MapOperationHandler ops(config, versions, recent, view_settings, tabs,
                            brushes, tilesets);
    MockFileDialogService mock_dialogs;
    ops.setFileDialogService(&mock_dialogs);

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

    // 1. User cancels Save dialog for untitled tab -> overall callback returns false
    bool got_result = false;
    bool all_saved = true;
    ops.saveAllModifiedAsync([&](bool ok) {
        got_result = true;
        all_saved = ok;
    });

    require(fs::exists(map0_path) && !tabs.getSession(0)->isModified(),
            "Named modified tab must save before prompting untitled tab");
    require(!got_result && mock_dialogs.pending_saves.size() == 1u,
            "Untitled modified tab must await async Save dialog");

    mock_dialogs.resolveNextSave(FileDialogResult{FileDialogOutcome::Cancelled, {}, {}});
    require(got_result && !all_saved,
            "Cancelling Save dialog for untitled tab must report failure");
    require(tabs.getSession(1)->isModified(),
            "Cancelled untitled tab must remain modified");

    // 2. User picks path -> saves and reports true
    got_result = false;
    all_saved = false;
    ops.saveAllModifiedAsync([&](bool ok) {
        got_result = true;
        all_saved = ok;
    });
    require(!got_result && mock_dialogs.pending_saves.size() == 1u,
            "Second run must prompt for untitled tab again");

    const fs::path map1_path = tmp.path / "saved_untitled.otbm";
    mock_dialogs.resolveNextSave(
        FileDialogResult{FileDialogOutcome::Selected, {map1_path}, {}});
    require(got_result && all_saved,
            "Selecting path for untitled tab must complete saveAllModifiedAsync(true)");
    require(fs::exists(map1_path) && !tabs.hasUnsavedChanges(),
            "All tabs must be clean after saveAllModifiedAsync succeeds");

    // 3. Closing session before async Save dialog completes is safe (no UAF)
    tabs.openMap(makeTestMap("Closing", {}), {});
    tabs.getSession(2)->setModified(true);
    const auto sid2 = tabs.getSession(2)->getID();

    bool closed_save_ok = true;
    bool closed_save_called = false;
    ops.saveSessionAsync(sid2, [&](bool ok) {
        closed_save_called = true;
        closed_save_ok = ok;
    });
    tabs.closeTab(2);
    mock_dialogs.resolveNextSave(
        FileDialogResult{FileDialogOutcome::Selected, {tmp.path / "ghost.otbm"}, {}});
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

    TempDirGuard tmp("tme_polish_utf8_dialog");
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
        SdlFileDialogService::formatDefaultSaveLocation(disk_dir, polish_file_utf8, {});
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

    // Queue & null/empty parent safety without a bound IWindow
    SdlFileDialogService svc; // window_ == nullptr
    svc.drainMainThreadCallbacks(); // empty queue noop

    // Empty/expired owner & null callbacks must safely noop
    svc.showOpenFileDialog({}, FileDialogOwnerToken{}, {});
    svc.showSaveFileDialog({}, FileDialogOwnerToken{}, {});
    svc.showOpenFolderDialog({}, FileDialogOwnerToken{}, {});

    bool expired_owner_called = false;
    svc.enqueueResultForTest(
        FileDialogOwnerToken{},
        [&](const FileDialogResult&) { expired_owner_called = true; },
        parsed);

    ScopedFileDialogOwner live_owner;
    svc.enqueueResultForTest(live_owner.token(), {}, parsed); // null callback

    bool valid_called = false;
    fs::path drained_path;
    svc.enqueueResultForTest(
        live_owner.token(),
        [&](const FileDialogResult& r) {
            valid_called = r.isSelected();
            if (r.isSelected()) {
                drained_path = r.firstPath();
            }
        },
        parsed);

    svc.drainMainThreadCallbacks();
    require(!expired_owner_called,
            "Expired/empty FileDialogOwnerToken callback must be dropped");
    require(valid_called && drained_path == disk_file &&
                MapEditor::Utils::fromUtf8Path(drained_path) == disk_file_utf8,
            "Live owner must receive lossless Polish UTF-8 path on drain");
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
    std::cout << "FileDialogServiceTests: all checks passed.\n";
    return 0;
}
