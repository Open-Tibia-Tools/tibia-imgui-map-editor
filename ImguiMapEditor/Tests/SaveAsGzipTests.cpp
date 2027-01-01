#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Compression/GzipCodec.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestEntry.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services;
using namespace MapEditor::Services::UserFeedback;
using MapEditor::TestSupport::drainCoordinator;
using MapEditor::TestSupport::IsolatedStorageEnv;
using MapEditor::TestSupport::MockFileDialogService;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

[[nodiscard]] bool isAsciiSafe(std::string_view text) noexcept {
  for (const char ch : text) {
    const auto u = static_cast<unsigned char>(ch);
    if (u >= 0x80u) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::unique_ptr<Domain::ChunkedMap>
makeMapForFamily(const fs::path &path, Domain::ServerFamily family,
                 uint16_t ground_id, uint16_t item_id) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  Domain::MapFormatProfile profile =
      Domain::resolveDefaultProfileForFamily(family);
  profile.compress_gzip = false;
  profile.source = Domain::FormatDetectionSource::ExplicitUser;

  const uint32_t client_ver =
      (family == Domain::ServerFamily::Canary) ? 1530u : 1098u;
  const uint32_t items_major =
      (family == Domain::ServerFamily::Canary)
          ? 4u
          : (family == Domain::ServerFamily::Srv ? 1u : 3u);
  const uint32_t items_minor =
      (family == Domain::ServerFamily::Canary)
          ? 4u
          : (family == Domain::ServerFamily::Srv ? 3u : 57u);
  map->createNew(64, 64, client_ver,
                 Domain::toRawOtbmVersion(profile.otbm_version), items_major,
                 items_minor, "SaveAsGzipTest");
  map->setFormatProfile(profile);
  if (!path.empty()) {
    map->setFilename(Utils::fromUtf8Path(path));
  }

  auto *tile = map->getOrCreateTile(Domain::Position(10, 12, 7));
  tile->setGround(std::make_unique<Domain::Item>(ground_id));
  tile->addItem(std::make_unique<Domain::Item>(item_id));
  return map;
}

void verifyTileContents(const Domain::ChunkedMap &map,
                        const Domain::Position &pos, uint16_t ground_id,
                        uint16_t item_id, std::string_view label) {
  const auto *tile = map.getTile(pos);
  require(tile != nullptr, std::string(label) + ": tile missing");
  require(tile->getGround() != nullptr &&
              tile->getGround()->getServerId() == ground_id,
          std::string(label) + ": ground item ID mismatch");
  require(tile->getItems().size() == 1u &&
              tile->getItems().front()->getServerId() == item_id,
          std::string(label) + ": stacked item ID mismatch");
}

struct CoordinatorFixture {
  IsolatedStorageEnv env;
  Services::ClientVersionRegistry registry;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service;
  MapTabManager tabs;
  MapLoadingService loader;
  FeedbackService feedback;
  MockFileDialogService file_dialogs;
  OperationCoordinator op_coord;
  MapSaveCoordinator saver;

  explicit CoordinatorFixture(std::string_view prefix)
      : env(prefix), registry(env.storage_paths),
        tileset_service(brush_registry),
        loader(registry, brush_registry, tileset_service),
        file_dialogs(MockFileDialogService::DispatchMode::ManualResolve),
        saver(tabs, loader, op_coord) {
    saver.setFeedbackSink(&feedback);
    saver.setFileDialogService(&file_dialogs);
  }
};

void testFormatRulesGzipWarning() {
  const auto crystal_profile =
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Canary);
  const auto tfs_profile =
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Tfs);
  const auto srv_profile =
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Srv);

  require(!Domain::resolveFormatRules(crystal_profile).warns_on_gzip_compression,
          "Protobuf/CrystalServer profile must not warn on GZIP compression");
  require(Domain::resolveFormatRules(tfs_profile).warns_on_gzip_compression,
          "TFS profile must warn on GZIP compression");
  require(Domain::resolveFormatRules(srv_profile).warns_on_gzip_compression,
          "SRV profile must warn on GZIP compression");

  std::cout << "[PASS] EffectiveFormatRules::warns_on_gzip_compression matrix\n";
}

void testCanaryDirectGzipRoundTripAndSubsequentSave() {
  CoordinatorFixture fx("tme_gzip_canary");
  const fs::path src_path = fx.env.tmp.path / "canary_src.otbm";
  const fs::path gz_path = fx.env.tmp.path / "canary_out.otbm";

  fx.tabs.openMap(makeMapForFamily(src_path, Domain::ServerFamily::Canary,
                                   4526u, 2160u),
                  src_path);
  auto *session = fx.tabs.getSession(0);
  require(session != nullptr && !session->getMap()->isCompressed(),
          "Canary map fixture must start uncompressed");
  session->setModified(true);

  fx.saver.saveActiveMapAsGzip();

  require(!fx.feedback.hasPendingModals(),
          "CrystalServer/Canary Save as GZIP must open Save As without warning modal");
  require(fx.file_dialogs.save_dialog_calls == 1 &&
              fx.file_dialogs.pending_saves.size() == 1u,
          "CrystalServer/Canary Save as GZIP must open Save As dialog immediately");
  const auto &opts = fx.file_dialogs.last_save_options;
  require(opts.filters.size() == 1u &&
              opts.filters.front().name == "GZIP Compressed Map" &&
              opts.filters.front().pattern == "otbm",
          "Save as GZIP dialog must use RME-matching GZIP Compressed Map (*.otbm) filter");
  require(opts.default_filename == "canary_src.otbm",
          "Save as GZIP dialog must preserve .otbm default filename");

  fx.file_dialogs.resolveNextSave(Core::FileDialogResult{
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {gz_path},
  });
  drainCoordinator(fx.op_coord);

  require(IO::GzipCodec::isGzipFile(gz_path),
          "Saved OTBM file must have GZIP magic header");
  require(session->getMap()->isCompressed() && !session->isModified() &&
              session->getFilePath() == gz_path,
          "Successful GZIP save must mark live map compressed, rebind path, and clear dirty");

  const auto read_res = IO::OtbmReader::read(gz_path);
  require(read_res.success && read_res.map != nullptr,
          "OtbmReader failed to reopen GZIP map: " + read_res.error);
  require(read_res.is_compressed && read_res.version.is_compressed &&
              read_res.map->isCompressed(),
          "Reopened GZIP OTBM must report is_compressed == true on header and map");
  verifyTileContents(*read_res.map, Domain::Position(10, 12, 7), 4526u, 2160u,
                     "Canary GZIP round-trip");

  // Subsequent Ctrl+S (saveActiveMap) must preserve GZIP compression.
  auto *second_tile =
      session->getMap()->getOrCreateTile(Domain::Position(11, 12, 7));
  second_tile->setGround(std::make_unique<Domain::Item>(4527u));
  second_tile->addItem(std::make_unique<Domain::Item>(2152u));
  session->setModified(true);

  fx.saver.saveActiveMap();
  drainCoordinator(fx.op_coord);

  require(IO::GzipCodec::isGzipFile(gz_path),
          "Subsequent Ctrl+S save must preserve GZIP compression");
  const auto reread = IO::OtbmReader::read(gz_path);
  require(reread.success && reread.is_compressed &&
              reread.version.is_compressed && reread.map != nullptr &&
              reread.map->isCompressed(),
          "Rereading map after Ctrl+S must keep GZIP header true");
  verifyTileContents(*reread.map, Domain::Position(10, 12, 7), 4526u, 2160u,
                     "Canary GZIP after Ctrl+S (tile 1)");
  verifyTileContents(*reread.map, Domain::Position(11, 12, 7), 4527u, 2152u,
                     "Canary GZIP after Ctrl+S (tile 2)");

  std::cout << "[PASS] Canary Save as GZIP round-trip and subsequent Ctrl+S preservation\n";
}

void testNonCrystalConfirmationGatingAndFailureSafety() {
  CoordinatorFixture fx("tme_gzip_tfs");
  const fs::path src_path = fx.env.tmp.path / "tfs_src.otbm";
  const fs::path gz_path = fx.env.tmp.path / "tfs_out.otbm";

  fx.tabs.openMap(
      makeMapForFamily(src_path, Domain::ServerFamily::Tfs, 100u, 2148u),
      src_path);
  auto *session = fx.tabs.getSession(0);
  require(session != nullptr && !session->getMap()->isCompressed(),
          "TFS map fixture must start uncompressed");

  // 1) Initial request warns before opening Save As dialog.
  fx.saver.saveActiveMapAsGzip();
  require(fx.file_dialogs.save_dialog_calls == 0,
          "TFS Save as GZIP must NOT open Save As dialog before confirmation");
  const auto modal = fx.feedback.frontModal();
  require(modal != nullptr && modal->kind == ModalKind::Choice &&
              modal->severity == Severity::Warning,
          "TFS Save as GZIP must post a Warning Choice confirmation");
  require(modal->options.size() == 2u &&
              modal->options[0].label == "Save as GZIP" &&
              modal->options[1].label == "Cancel" &&
              modal->options[1].emphasis == ButtonEmphasis::SubtleDismiss,
          "Confirmation must follow Pattern A with concrete labels [Save as GZIP] [Cancel]");
  require(isAsciiSafe(modal->title) && isAsciiSafe(modal->message) &&
              modal->message.find("TFS") != std::string::npos &&
              modal->message.find("CrystalServer") != std::string::npos,
          "Warning message must be ASCII-safe and explain server compatibility");

  // 2) Cancelling confirmation aborts without opening dialog or mutating profile.
  require(fx.feedback.resolveFrontChoice(1u, modal->id),
          "Failed cancelling GZIP confirmation");
  require(fx.file_dialogs.save_dialog_calls == 0 &&
              !session->getMap()->isCompressed(),
          "Cancelling confirmation must not open dialog or set compress_gzip");

  // 3) Confirming warning opens dialog; cancelling Save As leaves profile unchanged.
  fx.saver.saveActiveMapAsGzip();
  const auto modal2 = fx.feedback.frontModal();
  require(modal2 != nullptr && fx.feedback.resolveFrontChoice(0u, modal2->id),
          "Failed confirming TFS GZIP warning");
  require(fx.file_dialogs.save_dialog_calls == 1,
          "Confirming warning must open Save As dialog");
  fx.file_dialogs.resolveNextSave(Core::FileDialogResult{
      .outcome = Core::FileDialogOutcome::Cancelled,
  });
  require(!session->getMap()->isCompressed(),
          "Cancelling Save As dialog must not set compress_gzip");

  // 4) Failed write (directory path) must not mutate live compress_gzip.
  const fs::path bad_dir = fx.env.tmp.path / "not_a_file";
  fs::create_directories(bad_dir);
  fx.saver.saveActiveMapAsGzip();
  const auto modal3 = fx.feedback.frontModal();
  require(modal3 != nullptr && fx.feedback.resolveFrontChoice(0u, modal3->id),
          "Failed confirming TFS GZIP warning for failure test");
  fx.file_dialogs.resolveNextSave(Core::FileDialogResult{
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {bad_dir},
  });
  drainCoordinator(fx.op_coord);
  require(!session->getMap()->isCompressed(),
          "Failed GZIP save must not set compress_gzip on live map");
  fx.feedback.cancelAllPendingModals();

  // 5) Confirmed successful save writes valid GZIP OTBM and marks profile compressed.
  fx.saver.saveActiveMapAsGzip();
  const auto modal4 = fx.feedback.frontModal();
  require(modal4 != nullptr && fx.feedback.resolveFrontChoice(0u, modal4->id),
          "Failed confirming TFS GZIP warning for save");
  fx.file_dialogs.resolveNextSave(Core::FileDialogResult{
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {gz_path},
  });
  drainCoordinator(fx.op_coord);

  require(IO::GzipCodec::isGzipFile(gz_path) &&
              session->getMap()->isCompressed(),
          "Confirmed TFS GZIP save must write GZIP file and update live map profile");
  const auto read_res = IO::OtbmReader::read(gz_path);
  require(read_res.success && read_res.is_compressed &&
              read_res.version.is_compressed && read_res.map != nullptr &&
              read_res.map->isCompressed(),
          "OtbmReader must reopen TFS GZIP map with is_compressed == true");
  verifyTileContents(*read_res.map, Domain::Position(10, 12, 7), 100u, 2148u,
                     "TFS GZIP round-trip");

  // 6) SRV profile also requires warning; missing feedback_sink must abort safely.
  const fs::path srv_path = fx.env.tmp.path / "srv_src.otbm";
  fx.tabs.openMap(
      makeMapForFamily(srv_path, Domain::ServerFamily::Srv, 101u, 2149u),
      srv_path);
  fx.tabs.setActiveTab(1);
  auto *srv_session = fx.tabs.getSession(1);
  const int calls_before_srv = fx.file_dialogs.save_dialog_calls;

  fx.saver.saveActiveMapAsGzip();
  const auto srv_modal = fx.feedback.frontModal();
  require(srv_modal != nullptr && srv_modal->kind == ModalKind::Choice &&
              srv_modal->message.find("SRV") != std::string::npos &&
              fx.file_dialogs.save_dialog_calls == calls_before_srv,
          "SRV Save as GZIP must warn before opening Save As dialog");
  fx.feedback.cancelAllPendingModals();

  fx.saver.setFeedbackSink(nullptr);
  fx.saver.saveActiveMapAsGzip();
  require(fx.file_dialogs.save_dialog_calls == calls_before_srv &&
              !srv_session->getMap()->isCompressed(),
          "Non-Crystal Save as GZIP without feedback sink must abort instead of bypassing warning");
  fx.saver.setFeedbackSink(&fx.feedback);

  // 7) cancelPendingDialogs() invalidates a pending confirmation modal's owner token.
  fx.saver.saveActiveMapAsGzip();
  const auto stale_modal = fx.feedback.frontModal();
  require(stale_modal != nullptr && stale_modal->kind == ModalKind::Choice,
          "Expected pending confirmation modal before cancelPendingDialogs");
  fx.saver.cancelPendingDialogs();
  (void)fx.feedback.resolveFrontChoice(0u, stale_modal->id);
  require(fx.file_dialogs.save_dialog_calls == calls_before_srv,
          "Cancelled confirmation owner token must prevent opening Save As dialog");

  std::cout << "[PASS] Non-Crystal GZIP confirmation gating, SRV/null-sink safety, and cancel token\n";
}

void testMapSavingServiceTargetProfileSemantics() {
  TestHarness::ScopedTempDir tmp("tme_gzip_service_target");
  const fs::path const_out = tmp.path / "const_gzip.otbm";
  const fs::path mut_out = tmp.path / "mut_gzip.otbm";

  auto map =
      makeMapForFamily(tmp.path / "src.otbm", Domain::ServerFamily::Canary,
                       4526u, 2160u);
  Domain::MapFormatProfile gz_profile = map->getFormatProfile();
  gz_profile.compress_gzip = true;

  Services::MapSavingService saver;
  const Domain::ChunkedMap &const_ref = *map;
  const auto const_res =
      saver.save(const_out, const_ref,
                 Services::MapSaveOptions{.target_profile = gz_profile});
  require(const_res.success && IO::GzipCodec::isGzipFile(const_out),
          "Const MapSavingService::save with target_profile must write GZIP file");
  require(!map->isCompressed(),
          "Const MapSavingService::save must not mutate ChunkedMap::isCompressed()");

  const auto mut_res =
      saver.save(mut_out, *map,
                 Services::MapSaveOptions{.target_profile = gz_profile});
  require(mut_res.success && IO::GzipCodec::isGzipFile(mut_out),
          "Non-const MapSavingService::save with target_profile must write GZIP file");
  require(map->isCompressed(),
          "Non-const MapSavingService::save must sync target_profile on success");

  std::cout << "[PASS] MapSavingService target_profile const vs non-const semantics\n";
}

} // namespace

TME_TEST_MAIN(SaveAsGzipTests) {
  try {
    testFormatRulesGzipWarning();
    testCanaryDirectGzipRoundTripAndSubsequentSave();
    testNonCrystalConfirmationGatingAndFailureSafety();
    testMapSavingServiceTargetProfileSemantics();
    std::cout << "ALL SaveAsGzipTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SaveAsGzipTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
