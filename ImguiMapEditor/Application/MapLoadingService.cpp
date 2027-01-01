#include "Application/MapLoadingService.h"

#include "Brushes/BrushRegistry.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SecReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Map/MapOtbmLoadService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::AppLogic {
namespace {

/**
 * Main-thread-only RAII guard for freshly committed Stage 1 client data.
 * Held exclusively by Stage 2's on_complete callback (destroyed strictly on
 * the main thread after worker_thread_.join()) so BrushRegistry and
 * TilesetService are always unbound if Stage 2 is cancelled, fails, shuts down,
 * or its owner_token expires before on_complete runs.
 */
struct CommittedClientBindingGuard {
  const MapLoadingService *service = nullptr;
  std::shared_ptr<ClientDataLoadOutput> committed;
  bool bound = false;

  CommittedClientBindingGuard(const MapLoadingService *svc,
                              std::shared_ptr<ClientDataLoadOutput> data)
      : service(svc), committed(std::move(data)),
        bound(committed && committed->client_data != nullptr) {}

  CommittedClientBindingGuard(const CommittedClientBindingGuard &) = delete;
  CommittedClientBindingGuard &
  operator=(const CommittedClientBindingGuard &) = delete;

  ~CommittedClientBindingGuard() { unbindAndRelease(); }

  [[nodiscard]] ClientDataLoadOutput releaseForTransfer() noexcept {
    bound = false;
    ClientDataLoadOutput out;
    if (committed) {
      out = std::move(*committed);
      committed.reset();
    }
    return out;
  }

  void unbindAndRelease() noexcept {
    if (bound && service) {
      service->unbindClientData();
    }
    bound = false;
    committed.reset();
  }
};

/**
 * Main-thread-only RAII guard clearing partially or fully populated Stage 1
 * materials/tilesets/brushes unless ownership transfers cleanly to
 * commitClientOutput().
 */
struct Stage1MaterialsGuard {
  const MapLoadingService *service = nullptr;
  bool active = true;

  explicit Stage1MaterialsGuard(const MapLoadingService *svc) noexcept
      : service(svc) {}

  Stage1MaterialsGuard(const Stage1MaterialsGuard &) = delete;
  Stage1MaterialsGuard &operator=(const Stage1MaterialsGuard &) = delete;

  ~Stage1MaterialsGuard() { cleanup(); }

  void releaseForCommit() noexcept { active = false; }

  void cleanup() noexcept {
    if (active && service) {
      service->clientDataSync().prepareForAsyncClientLoad();
    }
    active = false;
  }
};

[[nodiscard]] bool launchClientStage(
    const MapLoadingService &service,
    Core::UserFeedback::IOperationRunner &runner,
    Core::ScopedOwnerToken owner_token,
    Core::UserFeedback::IFeedbackSink *feedback_sink,
    ClientDataWorkerRequest client_request, float progress_end,
    bool require_server_id_support, std::string title,
    std::string cancel_message, std::string busy_message, std::string source,
    std::function<void(ClientDataLoadOutput, Domain::ClientVersion)>
        on_committed,
    std::function<void(MapLoadingResult)> on_error) {
  if (runner.isRunning()) {
    Core::UserFeedback::postStatusOrLog(
        feedback_sink, Core::UserFeedback::Severity::Warning, source,
        std::move(busy_message));
    if (owner_token.isAlive() && on_error) {
      MapLoadingResult err;
      err.error = "Another operation is already in progress.";
      on_error(std::move(err));
    }
    return false;
  }

  // Clear registries on the main thread before worker populates Stage 1 data.
  service.clientDataSync().prepareForAsyncClientLoad();
  auto stage1_guard = std::make_shared<Stage1MaterialsGuard>(&service);
  auto client_req =
      std::make_shared<ClientDataWorkerRequest>(std::move(client_request));
  auto client_out = std::make_shared<ClientDataWorkerOutput>();
  const float assets_end = progress_end * 0.65f;
  const bool started = runner.startAsync(Core::UserFeedback::AsyncOperationSpec{
      .title = std::move(title),
      .initial_stage = "Loading client assets...",
      .initial_progress = 0.0f,
      .cancellable = true,
      .determinate = true,
      .cancel_overrides_completion = true,
      .resource_locks =
          Core::UserFeedback::OperationResourceLock::ClientRegistries,
      .modal_open_delay = std::chrono::milliseconds{0},
      .owner_token = owner_token,
      .worker =
          [&service, client_req, client_out, assets_end, progress_end](
              Core::UserFeedback::IProgressReporter &reporter)
          -> Core::UserFeedback::JobState {
        *client_out = MapLoadingService::runClientWorker(*client_req, reporter,
                                                         assets_end);
        if (client_out->cancelled || reporter.isCancelled()) {
          return Core::UserFeedback::JobState::Cancelled;
        }
        if (!client_out->success || !client_out->client_data) {
          return Core::UserFeedback::JobState::Failed;
        }
        service.clientDataSync().populateMaterialsOnWorker(
            *client_out, client_req->version_info,
            Core::UserFeedback::makeScaledIntProgress(reporter, assets_end,
                                                      progress_end),
            Core::UserFeedback::makeCancelPredicate(reporter));
        if (client_out->cancelled || reporter.isCancelled()) {
          return Core::UserFeedback::JobState::Cancelled;
        }
        return client_out->success ? Core::UserFeedback::JobState::Completed
                                   : Core::UserFeedback::JobState::Failed;
      },
      .on_complete =
          [&service, feedback_sink, stage1_guard, client_req, client_out,
           require_server_id_support, cancel_message = std::move(cancel_message),
           source, on_committed = std::move(on_committed),
           on_error](Core::UserFeedback::JobState final_state) mutable {
            if (final_state == Core::UserFeedback::JobState::Cancelled ||
                client_out->cancelled) {
              stage1_guard->cleanup();
              Core::UserFeedback::postStatusOrLog(
                  feedback_sink, Core::UserFeedback::Severity::Info, source,
                  std::move(cancel_message));
              return;
            }
            if (final_state != Core::UserFeedback::JobState::Completed ||
                !client_out->success || !client_out->client_data) {
              stage1_guard->cleanup();
              MapLoadingResult err;
              err.error = client_out->error.empty()
                              ? "Failed to load client data."
                              : std::move(client_out->error);
              if (on_error) {
                on_error(std::move(err));
              }
              return;
            }
            // Bind finalized ItemDefinitionStore/BrushRegistry/TilesetService
            // pointers and construct SpriteManager on the main thread before
            // Stage 2 map loading begins.
            ClientDataLoadOutput committed = service.commitClientOutput(
                std::move(*client_out), client_req->version_info);
            if (!committed.success || !committed.client_data) {
              stage1_guard->cleanup();
              MapLoadingResult err;
              err.error = committed.error.empty()
                              ? "Failed to commit client data."
                              : std::move(committed.error);
              if (on_error) {
                on_error(std::move(err));
              }
              return;
            }
            if (require_server_id_support &&
                !committed.client_data->hasServerIdSupport()) {
              stage1_guard->cleanup();
              MapLoadingResult err;
              err.error = "SEC maps require items.srv for server ID lookup";
              if (on_error) {
                on_error(std::move(err));
              }
              return;
            }
            stage1_guard->releaseForCommit();
            on_committed(std::move(committed), client_req->version_info);
          },
  });
  if (!started) {
    stage1_guard->cleanup();
    Core::UserFeedback::postStatusOrLog(
        feedback_sink, Core::UserFeedback::Severity::Warning, source,
        std::move(busy_message));
    if (owner_token.isAlive() && on_error) {
      MapLoadingResult err;
      err.error = "Another operation is already in progress.";
      on_error(std::move(err));
    }
  }
  return started;
}

template <typename MapOutT, typename RunMapFn, typename CommitMapFn>
[[nodiscard]] bool launchTwoStageAsyncLoad(
    const MapLoadingService &service,
    Core::UserFeedback::IOperationRunner &runner,
    Core::ScopedOwnerToken owner_token,
    Core::UserFeedback::IFeedbackSink *feedback_sink,
    std::optional<ClientDataWorkerRequest> client_request,
    bool require_server_id_support, std::string title,
    std::string map_stage_label, std::string cancel_message,
    RunMapFn &&run_map_fn, CommitMapFn &&commit_map_fn,
    std::function<void(MapLoadingResult)> on_finished) {
  auto launch_map_stage =
      [&service, &runner, owner_token, feedback_sink, title, map_stage_label,
       cancel_message, run_map = std::forward<RunMapFn>(run_map_fn),
       commit_map = std::forward<CommitMapFn>(commit_map_fn),
       on_finished](std::shared_ptr<ClientDataLoadOutput> committed,
                    std::optional<Domain::ClientVersion> committed_cv,
                    float progress_start) mutable -> bool {
    auto map_out = std::make_shared<MapOutT>();
    const Services::ClientDataService *active_cd =
        committed ? committed->client_data.get() : nullptr;
    auto binding_guard =
        std::make_shared<CommittedClientBindingGuard>(&service, committed);
    const bool started = runner.startAsync(
        Core::UserFeedback::AsyncOperationSpec{
            .title = title,
            .initial_stage = map_stage_label,
            .initial_progress = progress_start,
            .cancellable = true,
            .determinate = true,
            .cancel_overrides_completion = true,
            .modal_open_delay = std::chrono::milliseconds{0},
            .owner_token = owner_token,
            .worker =
                [map_out, committed = std::move(committed), committed_cv,
                 active_cd, progress_start, run_map = std::move(run_map)](
                    Core::UserFeedback::IProgressReporter &reporter)
                -> Core::UserFeedback::JobState {
              *map_out = run_map(
                  active_cd, committed_cv ? &*committed_cv : nullptr,
                  progress_start, reporter);
              if (map_out->cancelled || reporter.isCancelled()) {
                return Core::UserFeedback::JobState::Cancelled;
              }
              return map_out->success ? Core::UserFeedback::JobState::Completed
                                      : Core::UserFeedback::JobState::Failed;
            },
            .on_complete =
                [feedback_sink, map_out, binding_guard, cancel_message,
                 commit_map = std::move(commit_map),
                 on_finished](Core::UserFeedback::JobState final_state) mutable {
                  if (final_state == Core::UserFeedback::JobState::Cancelled ||
                      map_out->cancelled) {
                    binding_guard->unbindAndRelease();
                    Core::UserFeedback::postStatusOrLog(
                        feedback_sink, Core::UserFeedback::Severity::Info,
                        "MapLoad", cancel_message);
                    return;
                  }
                  ClientDataLoadOutput owned_client =
                      binding_guard->releaseForTransfer();
                  MapLoadingResult res = commit_map(std::move(*map_out),
                                                    std::move(owned_client));
                  if (on_finished) {
                    on_finished(std::move(res));
                  }
                },
        });
    if (!started) {
      binding_guard->unbindAndRelease();
      Core::UserFeedback::postStatusOrLog(
          feedback_sink, Core::UserFeedback::Severity::Warning, "MapLoad",
          "Cannot start map loading stage while another operation is in progress.");
      if (owner_token.isAlive() && on_finished) {
        MapLoadingResult err;
        err.error = "Failed to start map loading stage.";
        on_finished(std::move(err));
      }
    }
    return started;
  };

  if (!client_request.has_value()) {
    return launch_map_stage(nullptr, std::nullopt, 0.0f);
  }

  return launchClientStage(
      service, runner, std::move(owner_token), feedback_sink,
      std::move(*client_request), /*progress_end=*/0.40f,
      require_server_id_support, std::move(title), std::move(cancel_message),
      "Cannot load map while another operation is in progress.", "MapLoad",
      [launch_map_stage = std::move(launch_map_stage)](
          ClientDataLoadOutput committed,
          Domain::ClientVersion version_info) mutable {
        auto shared_committed =
            std::make_shared<ClientDataLoadOutput>(std::move(committed));
        if (!launch_map_stage(std::move(shared_committed),
                              std::move(version_info), 0.40f)) {
          spdlog::warn("Stage 2 map loading launch was rejected");
        }
      },
      std::move(on_finished));
}

} // namespace

void MapLoadingService::applySecMapMetadata(
    Domain::ChunkedMap &map, uint32_t client_version,
    const Services::ClientDataService *client_data) {
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = 1;
  map_version.client_version = client_version;
  map_version.items_major_version = 0;
  map_version.items_minor_version = 0;
  map.setVersion(map_version);

  Domain::MapFormatProfile profile;
  profile.server_family = Domain::ServerFamily::Srv;
  profile.source = Domain::FormatDetectionSource::DetectedFromFile;
  profile.container_format = Domain::MapContainerFormat::Sec;
  profile.otbm_version = Domain::OtbmVersion::V1;
  profile.compress_gzip = false;
  profile.spawn_mode = Domain::SpawnStorageMode::Unified;
  profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
  profile.zone_system_id.clear();
  profile.fluid_mapping =
      (client_data && client_data->getDetectedFluidMapping().has_value())
          ? *client_data->getDetectedFluidMapping()
          : Domain::FluidMapping::Srv;
  map.setFormatProfile(profile);
}

MapLoadingService::MapLoadingService(
    Services::ClientVersionRegistry &version_registry,
    ::MapEditor::Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service,
    const IO::ZoneCodecRegistry *zone_codecs)
    : version_registry_(version_registry), brush_registry_(brush_registry),
      owned_zone_codecs_(
          zone_codecs
              ? nullptr
              : std::make_unique<IO::ZoneCodecRegistry>(
                    IO::ZoneCodecRegistry::createDefault())),
      external_zone_codecs_(zone_codecs),
      client_data_sync_(version_registry_, brush_registry_, tileset_service),
      new_map_factory_(version_registry_, &zoneCodecs()) {}

MapLoadingService::~MapLoadingService() = default;

const IO::ZoneCodecRegistry &MapLoadingService::zoneCodecs() const noexcept {
  return external_zone_codecs_ ? *external_zone_codecs_ : *owned_zone_codecs_;
}

void MapLoadingService::setZoneCodecRegistry(
    const IO::ZoneCodecRegistry *zone_codecs) {
  external_zone_codecs_ = zone_codecs;
  if (external_zone_codecs_) {
    owned_zone_codecs_.reset();
  } else if (!owned_zone_codecs_) {
    owned_zone_codecs_ = std::make_unique<IO::ZoneCodecRegistry>(
        IO::ZoneCodecRegistry::createDefault());
  }
  new_map_factory_.setZoneCodecRegistry(&zoneCodecs());
}

MapLoadingResult MapLoadingService::createNewMapWithExistingClientData(
    const Domain::NewMapConfig &config,
    const Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) const {
  return new_map_factory_.createWithExistingClientData(
      config, existing_client_data, existing_sprite_manager);
}

ClientDataWorkerOutput MapLoadingService::runClientWorker(
    const ClientDataWorkerRequest &request,
    Core::UserFeedback::IProgressReporter &reporter, float progress_end) {
  ClientDataWorkerRequest req = request;
  req.progress =
      Core::UserFeedback::makeScaledIntProgress(reporter, 0.0f, progress_end);
  req.is_cancelled = Core::UserFeedback::makeCancelPredicate(reporter);
  return ClientDataWorkerLoader::load(req);
}

ClientDataLoadOutput MapLoadingService::commitClientOutput(
    ClientDataWorkerOutput worker_output,
    const Domain::ClientVersion &version_info) const {
  return client_data_sync_.commitWorkerOutput(std::move(worker_output),
                                              version_info);
}

MapLoadingService::OtbmLoadPlan MapLoadingService::prepareOtbmPlan(
    const std::filesystem::path &path, uint32_t current_client_index,
    const Services::ClientDataService *existing_client_data,
    bool ignore_signatures,
    const Domain::ClientVersion *existing_client_version) const {
  OtbmLoadPlan plan;
  plan.path = path;
  plan.resolved_client_index = current_client_index;
  plan.existing_client_data = existing_client_data;
  plan.zone_codecs = &zoneCodecs();
  plan.brush_registry = &brush_registry_;

  plan.header = IO::OtbmReader::readHeader(path);
  if (!plan.header.success) {
    plan.error = plan.header.error.empty() ? "Failed to read OTBM map header"
                                           : plan.header.error;
    return plan;
  }

  if (existing_client_data) {
    if (existing_client_version != nullptr) {
      plan.existing_client_version = *existing_client_version;
    } else if (const auto *cv = version_registry_.findBestByVersion(
                   existing_client_data->getClientVersion())) {
      plan.existing_client_version = *cv;
    }
    plan.ok = true;
    return plan;
  }

  if (!client_data_sync_.resolveClientIndexForOtbm(
          path, plan.header, plan.resolved_client_index, plan.error)) {
    return plan;
  }

  plan.client_request = client_data_sync_.buildWorkerRequest(
      plan.resolved_client_index, path, std::nullopt, ignore_signatures,
      plan.error);
  if (!plan.client_request.has_value()) {
    if (plan.error.empty()) {
      plan.error = "Failed to prepare client data load request.";
    }
    return plan;
  }

  plan.ok = true;
  return plan;
}

MapLoadingService::OtbmMapOutput MapLoadingService::runOtbmMapWorker(
    const OtbmLoadPlan &plan,
    const Services::ClientDataService *active_client_data,
    const Domain::ClientVersion *active_client_version, float progress_start,
    Core::UserFeedback::IProgressReporter &reporter) {
  OtbmMapOutput out;
  const Services::ClientDataService *active_cd =
      active_client_data ? active_client_data : plan.existing_client_data;
  const Domain::ClientVersion *active_cv =
      active_client_version
          ? active_client_version
          : (plan.existing_client_version ? &*plan.existing_client_version
                                          : nullptr);
  const uint32_t map_client_ver =
      active_cv ? active_cv->getVersion()
                : (active_cd ? active_cd->getClientVersion() : 0u);

  Services::OtbmMapLoadRequest load_req;
  load_req.path = plan.path;
  load_req.preloaded_header = plan.header;
  load_req.client_data = active_cd;
  load_req.client_version = active_cv;
  load_req.zone_codecs = plan.zone_codecs;
  // BrushRegistry is sealed and read-only during Stage 2; run optional border
  // flag reconstruction on the worker thread to keep main-thread commit fast.
  load_req.brush_registry = plan.brush_registry;
  load_req.map_client_version = map_client_ver;
  load_req.scan_map_local_creatures = !plan.client_request.has_value();
  load_req.progress = Core::UserFeedback::makeScaledIntProgress(
      reporter, progress_start, 1.0f);
  load_req.is_cancelled = Core::UserFeedback::makeCancelPredicate(reporter);

  out.map_output = Services::MapOtbmLoadService::load(load_req);
  if (out.map_output.cancelled || reporter.isCancelled()) {
    out.cancelled = true;
    out.error = "Map loading cancelled";
    return out;
  }
  if (!out.map_output.success || !out.map_output.map) {
    out.error = out.map_output.error.empty() ? "Failed to read OTBM map"
                                             : out.map_output.error;
    return out;
  }

  out.success = true;
  return out;
}

MapLoadingResult MapLoadingService::commitOtbmMapOutput(
    const OtbmLoadPlan &plan, OtbmMapOutput map_output,
    ClientDataLoadOutput committed_client,
    Services::ClientDataService *existing_client_data,
    const std::function<bool(Domain::ChunkedMap &)> &before_creature_commit)
    const {
  MapLoadingResult result;
  result.warnings = std::move(map_output.map_output.warnings);
  if (map_output.cancelled || !map_output.success ||
      !map_output.map_output.map) {
    if (committed_client.client_data) {
      unbindClientData();
    }
    result.error = map_output.error;
    return result;
  }

  auto loaded_map = std::move(map_output.map_output.map);
  if (plan.brush_registry == nullptr) {
    if (const size_t opt_count =
            Services::MapOtbmLoadService::reconstructOptionalBorderFlags(
                *loaded_map, brush_registry_);
        opt_count > 0) {
      spdlog::debug(
          "[MapLoadingService] Reconstructed optional border flags on {} OTBM tiles",
          opt_count);
    }
  }

  // Validate compatibility (e.g. second-map workspace intent) BEFORE mutating
  // shared existing_client_data_, BrushRegistry, or TilesetService.
  if (before_creature_commit && !before_creature_commit(*loaded_map)) {
    if (committed_client.client_data) {
      unbindClientData();
    }
    result.rejected_by_validator = true;
    return result;
  }

  Services::ClientDataService *commit_cd = existing_client_data;
  if (committed_client.client_data) {
    commit_cd = committed_client.client_data.get();
    result.client_data = std::move(committed_client.client_data);
    result.sprite_manager = std::move(committed_client.sprite_manager);
  }

  if (commit_cd) {
    const auto commit = Services::MapSidecarLoader::applySidecarCreatureCommit(
        *loaded_map, *commit_cd, map_output.map_output.sidecars);
    if (commit.catalog_mutated) {
      client_data_sync_.syncCreatureBrushesAndTilesets(*commit_cd);
    }
  }

  result.camera_center = map_output.map_output.camera_center;
  result.map = std::move(loaded_map);
  result.success = true;
  return result;
}

bool MapLoadingService::startOtbmLoad(
    Core::UserFeedback::IOperationRunner &runner,
    Core::ScopedOwnerToken owner_token,
    Core::UserFeedback::IFeedbackSink *feedback_sink, OtbmLoadPlan plan,
    Services::ClientDataService *existing_client_data,
    std::function<void(MapLoadingResult)> on_finished,
    std::function<bool(Domain::ChunkedMap &)> before_creature_commit) const {
  if (!plan.ok) {
    if (owner_token.isAlive() && on_finished) {
      MapLoadingResult err;
      err.error = plan.error.empty() ? "Failed to prepare OTBM map load."
                                     : std::move(plan.error);
      on_finished(std::move(err));
    }
    return false;
  }

  auto shared_plan = std::make_shared<OtbmLoadPlan>(std::move(plan));
  const auto client_req = shared_plan->client_request;
  return launchTwoStageAsyncLoad<OtbmMapOutput>(
      *this, runner, std::move(owner_token), feedback_sink, client_req,
      /*require_server_id_support=*/false, "Loading Map",
      "Loading OTBM map...", "Map loading cancelled.",
      [shared_plan](const Services::ClientDataService *cd,
                    const Domain::ClientVersion *cv, float progress_start,
                    Core::UserFeedback::IProgressReporter &reporter) {
        return runOtbmMapWorker(*shared_plan, cd, cv, progress_start, reporter);
      },
      [this, shared_plan, existing_client_data,
       before_creature_commit = std::move(before_creature_commit)](
          OtbmMapOutput map_out, ClientDataLoadOutput committed) {
        return commitOtbmMapOutput(*shared_plan, std::move(map_out),
                                   std::move(committed), existing_client_data,
                                   before_creature_commit);
      },
      std::move(on_finished));
}

MapLoadingService::SecLoadPlan MapLoadingService::prepareSecPlan(
    const std::filesystem::path &directory, uint32_t current_client_index,
    const Services::ClientDataService *existing_client_data) const {
  SecLoadPlan plan;
  plan.directory = directory;
  plan.resolved_client_index = current_client_index;
  plan.existing_client_data = existing_client_data;
  plan.brush_registry = &brush_registry_;

  if (existing_client_data) {
    if (existing_client_data->getDataSource() == Domain::ItemDataSource::SRV &&
        existing_client_data->hasServerIdSupport()) {
      plan.ok = true;
    } else {
      plan.error =
          "Cannot open a SEC map while a non-SRV client is loaded. "
          "Close open maps and switch to an SRV client profile first.";
    }
    return plan;
  }

  if (current_client_index == 0) {
    plan.error =
        "Client version must be specified for SEC maps (no auto-detect)";
    return plan;
  }

  plan.client_request = client_data_sync_.buildWorkerRequest(
      current_client_index, directory, Domain::ItemDataSource::SRV, false,
      plan.error);
  if (!plan.client_request.has_value()) {
    if (plan.error.empty()) {
      plan.error = "Failed to load client data. SEC maps require items.srv.";
    }
    return plan;
  }

  plan.ok = true;
  return plan;
}

MapLoadingService::SecMapOutput MapLoadingService::runSecMapWorker(
    const SecLoadPlan &plan,
    const Services::ClientDataService *active_client_data, float progress_start,
    Core::UserFeedback::IProgressReporter &reporter) {
  SecMapOutput out;
  const Services::ClientDataService *active_cd =
      active_client_data ? active_client_data : plan.existing_client_data;
  if (!active_cd || !active_cd->hasServerIdSupport()) {
    out.error = "SEC maps require items.srv for server ID lookup";
    return out;
  }

  auto loaded_map = std::make_unique<Domain::ChunkedMap>();
  const auto sec_progress = Core::UserFeedback::makeScaledIntProgress(
      reporter, progress_start, 1.0f);
  const auto cancel_pred = Core::UserFeedback::makeCancelPredicate(reporter);
  const IO::SecResult sec_res = IO::SecReader::read(
      plan.directory, *loaded_map, &active_cd->getItemDefinitionStore(),
      sec_progress, cancel_pred);

  if (sec_res.cancelled || reporter.isCancelled()) {
    out.cancelled = true;
    out.error = "SEC loading cancelled";
    return out;
  }
  if (!sec_res.success) {
    out.error =
        sec_res.error.empty() ? "Failed to load SEC map" : sec_res.error;
    return out;
  }

  loaded_map->setName(Utils::fromUtf8Path(plan.directory.filename()));
  if (plan.brush_registry != nullptr &&
      !active_cd->getItemDefinitionStore().hasBorderBindings()) {
    if (const size_t opt_count =
            Services::MapOtbmLoadService::reconstructOptionalBorderFlags(
                *loaded_map, *plan.brush_registry);
        opt_count > 0) {
      spdlog::debug(
          "[MapLoadingService] Reconstructed optional border flags on {} SEC tiles",
          opt_count);
    }
  }
  out.map = std::move(loaded_map);
  out.success = true;
  return out;
}

MapLoadingResult MapLoadingService::commitSecMapOutput(
    const SecLoadPlan &plan, SecMapOutput map_output,
    ClientDataLoadOutput committed_client,
    const Services::ClientDataService *existing_client_data) const {
  MapLoadingResult result;
  if (map_output.cancelled || !map_output.success || !map_output.map) {
    if (committed_client.client_data) {
      unbindClientData();
    }
    result.error = map_output.error;
    return result;
  }

  const Services::ClientDataService *meta_cd = existing_client_data;
  uint32_t client_ver =
      existing_client_data ? existing_client_data->getClientVersion() : 0u;
  if (committed_client.client_data) {
    meta_cd = committed_client.client_data.get();
    client_ver = plan.client_request.has_value()
                     ? plan.client_request->version_info.getVersion()
                     : committed_client.client_data->getClientVersion();
    result.client_data = std::move(committed_client.client_data);
    result.sprite_manager = std::move(committed_client.sprite_manager);
  }

  if (plan.brush_registry == nullptr) {
    if (const size_t opt_count =
            Services::MapOtbmLoadService::reconstructOptionalBorderFlags(
                *map_output.map, brush_registry_);
        opt_count > 0) {
      spdlog::debug(
          "[MapLoadingService] Reconstructed optional border flags on {} SEC tiles",
          opt_count);
    }
  }

  applySecMapMetadata(*map_output.map, client_ver, meta_cd);
  result.camera_center =
      Services::MapOtbmLoadService::findCameraCenter(*map_output.map);
  result.map = std::move(map_output.map);
  result.success = true;
  return result;
}

bool MapLoadingService::startSecLoad(
    Core::UserFeedback::IOperationRunner &runner,
    Core::ScopedOwnerToken owner_token,
    Core::UserFeedback::IFeedbackSink *feedback_sink, SecLoadPlan plan,
    const Services::ClientDataService *existing_client_data,
    std::function<void(MapLoadingResult)> on_finished) const {
  if (!plan.ok) {
    if (owner_token.isAlive() && on_finished) {
      MapLoadingResult err;
      err.error = plan.error.empty() ? "Failed to prepare SEC map load."
                                     : std::move(plan.error);
      on_finished(std::move(err));
    }
    return false;
  }

  auto shared_plan = std::make_shared<SecLoadPlan>(std::move(plan));
  const auto client_req = shared_plan->client_request;
  return launchTwoStageAsyncLoad<SecMapOutput>(
      *this, runner, std::move(owner_token), feedback_sink, client_req,
      /*require_server_id_support=*/true, "Loading SEC Map",
      "Loading SEC map...", "SEC map loading cancelled.",
      [shared_plan](const Services::ClientDataService *cd,
                    const Domain::ClientVersion * /*cv*/, float progress_start,
                    Core::UserFeedback::IProgressReporter &reporter) {
        return runSecMapWorker(*shared_plan, cd, progress_start, reporter);
      },
      [this, shared_plan, existing_client_data](
          SecMapOutput map_out, ClientDataLoadOutput committed) {
        return commitSecMapOutput(*shared_plan, std::move(map_out),
                                  std::move(committed), existing_client_data);
      },
      std::move(on_finished));
}

MapLoadingService::NewMapLoadPlan MapLoadingService::prepareNewMapPlan(
    const Domain::NewMapConfig &config, uint32_t current_client_index) const {
  NewMapLoadPlan plan;
  plan.config = config;
  plan.resolved_client_index =
      config.client_index != 0u ? config.client_index : current_client_index;

  plan.client_request = client_data_sync_.buildWorkerRequest(
      plan.resolved_client_index, {}, std::nullopt, false, plan.error);
  if (!plan.client_request.has_value()) {
    if (plan.error.empty()) {
      plan.error = "Failed to prepare client data load request.";
    }
    return plan;
  }

  plan.ok = true;
  return plan;
}

bool MapLoadingService::startNewMapLoad(
    Core::UserFeedback::IOperationRunner &runner,
    Core::ScopedOwnerToken owner_token,
    Core::UserFeedback::IFeedbackSink *feedback_sink, NewMapLoadPlan plan,
    std::function<void(MapLoadingResult)> on_finished) const {
  if (!plan.ok || !plan.client_request.has_value()) {
    if (owner_token.isAlive() && on_finished) {
      MapLoadingResult err;
      err.error = plan.error.empty()
                      ? "Failed to prepare client data load request."
                      : std::move(plan.error);
      on_finished(std::move(err));
    }
    return false;
  }

  const Domain::NewMapConfig config = std::move(plan.config);
  const uint32_t client_index = plan.resolved_client_index;
  auto on_committed = [this, config, client_index, on_finished](
                          ClientDataLoadOutput committed,
                          Domain::ClientVersion /*version_info*/) mutable {
    MapLoadingResult res = new_map_factory_.createForClientIndex(
        config, client_index, std::move(committed.client_data),
        std::move(committed.sprite_manager));
    if (!res.success || !on_finished) {
      unbindClientData();
    }
    if (on_finished) {
      on_finished(std::move(res));
    }
  };
  return launchClientStage(
      *this, runner, std::move(owner_token), feedback_sink,
      std::move(*plan.client_request), /*progress_end=*/1.0f,
      /*require_server_id_support=*/false, "Creating New Map",
      "New map creation cancelled.",
      "Cannot create new map while another operation is in progress.", "MapNew",
      std::move(on_committed), std::move(on_finished));
}

} // namespace MapEditor::AppLogic
