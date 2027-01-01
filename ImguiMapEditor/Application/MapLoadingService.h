#pragma once

#include "Application/ClientDataWorkerLoader.h"
#include "Application/MapClientDataSynchronizer.h"
#include "Application/MapLoadingTypes.h"
#include "Application/NewMapFactory.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Core/ScopedOwnerToken.h"
#include "Domain/ClientVersion.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapOtbmLoadService.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
class ClientDataService;
class SpriteManager;
class TilesetService;
} // namespace Services

namespace AppLogic {

/**
 * Unified map-loading pipeline orchestrating OTBM, SEC, and New Map startup
 * loads over IOperationRunner:
 * - Stage 1 (worker, when client not yet loaded): ClientDataWorkerLoader
 * - Stage 1 commit (main thread): materials.xml, <metaitem>, brushes, border
 *   metadata, sealCatalog(), and SpriteManager init — BEFORE any map parse
 * - Stage 2 (worker): MapOtbmLoadService or SecReader (or main-thread
 *   NewMapFactory for empty new maps)
 * - Stage 2 commit (main thread): optional border flag reconstruction,
 *   sidecar creature commit, SEC metadata, and resource transfer with RAII
 *   CommittedClientBindingGuard cleanup on cancel/error/owner expiry.
 */
class MapLoadingService {
public:
  struct OtbmLoadPlan {
    bool ok = false;
    std::string error;
    std::filesystem::path path;
    IO::OtbmResult header;
    uint32_t resolved_client_index = 0;
    std::optional<ClientDataWorkerRequest> client_request;
    const Services::ClientDataService *existing_client_data = nullptr;
    std::optional<Domain::ClientVersion> existing_client_version;
    const IO::ZoneCodecRegistry *zone_codecs = nullptr;
    const Brushes::BrushRegistry *brush_registry = nullptr;
  };

  struct OtbmMapOutput {
    bool success = false;
    bool cancelled = false;
    std::string error;
    Services::OtbmMapLoadResult map_output;
  };

  struct SecLoadPlan {
    bool ok = false;
    std::string error;
    std::filesystem::path directory;
    uint32_t resolved_client_index = 0;
    std::optional<ClientDataWorkerRequest> client_request;
    const Services::ClientDataService *existing_client_data = nullptr;
    const Brushes::BrushRegistry *brush_registry = nullptr;
  };

  struct SecMapOutput {
    bool success = false;
    bool cancelled = false;
    std::string error;
    std::unique_ptr<Domain::ChunkedMap> map;
  };

  struct NewMapLoadPlan {
    bool ok = false;
    std::string error;
    Domain::NewMapConfig config;
    uint32_t resolved_client_index = 0;
    std::optional<ClientDataWorkerRequest> client_request;
  };

  MapLoadingService(Services::ClientVersionRegistry &version_registry,
                    MapEditor::Brushes::BrushRegistry &brush_registry,
                    Services::TilesetService &tileset_service,
                    const IO::ZoneCodecRegistry *zone_codecs = nullptr);

  ~MapLoadingService();

  MapLoadingService(const MapLoadingService &) = delete;
  MapLoadingService &operator=(const MapLoadingService &) = delete;

  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs);
  [[nodiscard]] const IO::ZoneCodecRegistry &zoneCodecs() const noexcept;

  void unbindClientData() const { client_data_sync_.unbindClientData(); }
  [[nodiscard]] const MapClientDataSynchronizer &
  clientDataSync() const noexcept {
    return client_data_sync_;
  }
  [[nodiscard]] const Services::ClientVersionRegistry &
  versionRegistry() const noexcept {
    return version_registry_;
  }
  [[nodiscard]] const Brushes::BrushRegistry &brushRegistry() const noexcept {
    return brush_registry_;
  }

  static void applySecMapMetadata(
      Domain::ChunkedMap &map, uint32_t client_version,
      const Services::ClientDataService *client_data);

  /**
   * Fast in-memory empty map creation reusing already-loaded client data
   * (e.g., editor-state Ctrl+N). Does not reload or destroy ClientDataService.
   */
  [[nodiscard]] MapLoadingResult createNewMapWithExistingClientData(
      const Domain::NewMapConfig &config,
      const Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager) const;

  // Stage 1 shared client asset loader + main-thread commit
  [[nodiscard]] static ClientDataWorkerOutput runClientWorker(
      const ClientDataWorkerRequest &request,
      Core::UserFeedback::IProgressReporter &reporter,
      float progress_end = 0.35f);

  [[nodiscard]] ClientDataLoadOutput commitClientOutput(
      ClientDataWorkerOutput worker_output,
      const Domain::ClientVersion &version_info) const;

  // Unified OTBM load pipeline
  [[nodiscard]] OtbmLoadPlan prepareOtbmPlan(
      const std::filesystem::path &path, uint32_t current_client_index,
      const Services::ClientDataService *existing_client_data,
      bool ignore_signatures = false,
      const Domain::ClientVersion *existing_client_version = nullptr) const;

  [[nodiscard]] static OtbmMapOutput runOtbmMapWorker(
      const OtbmLoadPlan &plan,
      const Services::ClientDataService *active_client_data,
      const Domain::ClientVersion *active_client_version, float progress_start,
      Core::UserFeedback::IProgressReporter &reporter);

  [[nodiscard]] MapLoadingResult commitOtbmMapOutput(
      const OtbmLoadPlan &plan, OtbmMapOutput map_output,
      ClientDataLoadOutput committed_client,
      Services::ClientDataService *existing_client_data,
      const std::function<bool(Domain::ChunkedMap &)> &before_creature_commit =
          {}) const;

  [[nodiscard]] bool startOtbmLoad(
      Core::UserFeedback::IOperationRunner &runner,
      Core::ScopedOwnerToken owner_token,
      Core::UserFeedback::IFeedbackSink *feedback_sink, OtbmLoadPlan plan,
      Services::ClientDataService *existing_client_data,
      std::function<void(MapLoadingResult)> on_finished,
      std::function<bool(Domain::ChunkedMap &)> before_creature_commit =
          {}) const;

  // Unified SEC load pipeline
  [[nodiscard]] SecLoadPlan prepareSecPlan(
      const std::filesystem::path &directory, uint32_t current_client_index,
      const Services::ClientDataService *existing_client_data) const;

  [[nodiscard]] static SecMapOutput runSecMapWorker(
      const SecLoadPlan &plan,
      const Services::ClientDataService *active_client_data,
      float progress_start, Core::UserFeedback::IProgressReporter &reporter);

  [[nodiscard]] MapLoadingResult commitSecMapOutput(
      const SecLoadPlan &plan, SecMapOutput map_output,
      ClientDataLoadOutput committed_client,
      const Services::ClientDataService *existing_client_data) const;

  [[nodiscard]] bool startSecLoad(
      Core::UserFeedback::IOperationRunner &runner,
      Core::ScopedOwnerToken owner_token,
      Core::UserFeedback::IFeedbackSink *feedback_sink, SecLoadPlan plan,
      const Services::ClientDataService *existing_client_data,
      std::function<void(MapLoadingResult)> on_finished) const;

  // Unified New Map load pipeline (when client is not yet loaded, e.g. Startup)
  [[nodiscard]] NewMapLoadPlan prepareNewMapPlan(
      const Domain::NewMapConfig &config, uint32_t current_client_index) const;

  [[nodiscard]] bool startNewMapLoad(
      Core::UserFeedback::IOperationRunner &runner,
      Core::ScopedOwnerToken owner_token,
      Core::UserFeedback::IFeedbackSink *feedback_sink, NewMapLoadPlan plan,
      std::function<void(MapLoadingResult)> on_finished) const;

private:
  Services::ClientVersionRegistry &version_registry_;
  MapEditor::Brushes::BrushRegistry &brush_registry_;
  std::unique_ptr<IO::ZoneCodecRegistry> owned_zone_codecs_;
  const IO::ZoneCodecRegistry *external_zone_codecs_ = nullptr;

  MapClientDataSynchronizer client_data_sync_;
  NewMapFactory new_map_factory_;
};

} // namespace AppLogic
} // namespace MapEditor
