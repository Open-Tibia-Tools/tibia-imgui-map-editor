#include "Application/MapClientDataSynchronizer.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/CreatureImportService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>

namespace MapEditor::AppLogic {
namespace {

bool isSyncFilePresent(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::exists(p, ec) && !ec &&
         !std::filesystem::is_directory(p, ec) && !ec;
}

} // namespace

MapClientDataSynchronizer::MapClientDataSynchronizer(
    Services::ClientVersionRegistry &version_registry,
    Brushes::BrushRegistry &brush_registry,
    Services::TilesetService &tileset_service)
    : version_registry_(version_registry), brush_registry_(brush_registry),
      tileset_service_(tileset_service) {}

void MapClientDataSynchronizer::unbindClientData() const {
  brush_registry_.setClientDataService(nullptr);
  tileset_service_.setClientDataService(nullptr);
}

void MapClientDataSynchronizer::prepareForAsyncClientLoad() const {
  tileset_service_.clear();
  brush_registry_.clearMaterials();
  unbindClientData();
}

bool MapClientDataSynchronizer::loadMaterialsAndOverrides(
    Services::ClientDataService &client_data,
    const Domain::ClientVersion &version_info,
    const ClientDataWorkerOutput &worker_output,
    bool precleared,
    const Services::LoadProgressCallback &progress,
    const std::function<bool()> &is_cancelled) const {
  Brushes::Xml::MaterialsLoadReport materials_report;
  const auto &version_data_path = worker_output.version_data_path;

  const bool skip_bundled_items =
      worker_output.loaded_items_xml || worker_output.has_override_items_xml;
  const bool skip_bundled_creatures =
      worker_output.loaded_creatures_xml ||
      worker_output.has_override_creatures_xml;

  if (version_data_path.empty()) {
    spdlog::warn(
        "Data directory '{}' not found. Skipping materials/tilesets/palettes loading.",
        version_info.getDataDirectory());
  } else {
    spdlog::info("Loading materials from: {}",
                 Utils::fromUtf8Path(version_data_path));
    Services::MaterialsLoadOptions materials_options{
        .skip_bundled_items = skip_bundled_items,
        .skip_bundled_creatures = skip_bundled_creatures,
        .precleared = precleared,
        .target_client_data = &client_data,
        .progress = progress,
        .is_cancelled = is_cancelled,
    };
    materials_report = tileset_service_.loadMaterials(
        version_data_path, {}, std::move(materials_options));
    if (materials_report.cancelled || (is_cancelled && is_cancelled())) {
      return false;
    }
    if (!materials_report.ok) {
      spdlog::warn(
          "materials.xml not found in '{}'. Falling back to direct loading.",
          Utils::fromUtf8Path(version_data_path));
      if (progress) {
        progress(35, "Loading tilesets...");
      }
      if (!tileset_service_.loadTilesets(version_data_path, &client_data)) {
        spdlog::warn("No tilesets found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
      if (is_cancelled && is_cancelled()) {
        return false;
      }
      if (progress) {
        progress(75, "Loading palettes...");
      }
      if (!tileset_service_.loadPalettes(version_data_path)) {
        spdlog::warn("No palettes found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
    }
  }

  if (is_cancelled && is_cancelled()) {
    return false;
  }

  if (!worker_output.loaded_items_xml && !materials_report.loaded_items) {
    spdlog::warn("No items.xml loaded. Item names may be missing.");
  }

  if (!worker_output.loaded_creatures_xml &&
      !materials_report.loaded_creatures && client_data.getCreatures().empty()) {
    spdlog::warn("No creature data loaded. Spawns may look incorrect.");
  }
  return true;
}

void MapClientDataSynchronizer::populateMaterialsOnWorker(
    ClientDataWorkerOutput &worker_output,
    const Domain::ClientVersion &version_info,
    const Services::LoadProgressCallback &progress,
    const std::function<bool()> &is_cancelled) const {
  if (!worker_output.success || !worker_output.client_data) {
    return;
  }
  if (is_cancelled && is_cancelled()) {
    worker_output.cancelled = true;
    worker_output.success = false;
    worker_output.error = "Client loading cancelled";
    return;
  }

  Brushes::BrushRegistry::ScopedListenerSuppression suppress(brush_registry_);
  auto scaled_materials_progress =
      progress ? Services::LoadProgressCallback(
                     [&progress](int pct, const std::string &stage) {
                       progress((std::clamp(pct, 0, 100) * 85) / 100, stage);
                     })
               : Services::LoadProgressCallback{};

  if (!loadMaterialsAndOverrides(*worker_output.client_data, version_info,
                                 worker_output, /*precleared=*/true,
                                 scaled_materials_progress, is_cancelled)) {
    worker_output.cancelled = true;
    worker_output.success = false;
    worker_output.error = "Client loading cancelled";
    return;
  }

  if (progress) {
    progress(90, "Binding brushes and preview rules...");
  }
  syncBrushAndCreatureBindings(*worker_output.client_data);
  if (is_cancelled && is_cancelled()) {
    worker_output.cancelled = true;
    worker_output.success = false;
    worker_output.error = "Client loading cancelled";
    return;
  }
  worker_output.client_data->getMutableItemDefinitionStore().sealCatalog();
  worker_output.materials_populated = true;
  if (progress) {
    progress(100, "Materials ready");
  }
}

void MapClientDataSynchronizer::syncBrushAndCreatureBindings(
    Services::ClientDataService &client_data) const {
  for (const auto *brush : brush_registry_.getAllBrushes()) {
    const auto *wall_brush =
        MapEditor::Brushes::asBrush<MapEditor::Brushes::WallBrush>(brush);
    if (!wall_brush ||
        wall_brush->getType() != MapEditor::Brushes::BrushType::Wall) {
      continue;
    }

    wall_brush->forEachDoorTogglePair([&](uint16_t from_id, uint16_t to_id) {
      client_data.registerDoorToggleMapping(from_id, to_id);
    });
  }

  const auto &storage_paths = version_registry_.getStoragePaths();
  const auto user_preview_toml = storage_paths.getPreviewItemsTomlPath();
  const auto bundled_preview_toml =
      storage_paths.findBundledPreviewItemsToml();
  bool loaded_base_toml = false;
  if (isSyncFilePresent(bundled_preview_toml)) {
    loaded_base_toml = client_data.loadPreviewItemsToml(bundled_preview_toml);
  }
  if (isSyncFilePresent(user_preview_toml)) {
    (void)client_data.loadPreviewItemsToml(
        user_preview_toml, /*layer_on_existing=*/loaded_base_toml);
  } else if (!loaded_base_toml) {
    client_data.rebuildPreviewInteractions();
  }

  syncCreatureBrushesAndTilesets(client_data);
}

void MapClientDataSynchronizer::syncCreatureBrushesAndTilesets(
    const Services::ClientDataService &client_data) const {
  (void)Services::CreatureImportService::syncCreatureBrushesAndTilesets(
      client_data, &brush_registry_, &tileset_service_,
      /*ensure_imported_tileset=*/true);
}

bool MapClientDataSynchronizer::resolveClientIndexForOtbm(
    const std::filesystem::path &path, const IO::OtbmResult &header,
    uint32_t &current_client_index, std::string &error_out) const {
  const uint32_t otb_minor = header.version.client_version_minor;
  spdlog::info("Map OTB minor version: {}", otb_minor);

  if (current_client_index != 0) {
    spdlog::info("Using user-selected client index: {}", current_client_index);
    return true;
  }

  const Domain::ClientVersion *version = nullptr;
  const bool is_protobuf_map =
      IO::MapFormatDetector::isHeaderProtobufMap(path, header);
  const auto data_root = version_registry_.getStoragePaths().getBundledDataDir();

  if (is_protobuf_map) {
    for (const auto *cv : version_registry_.getAllVersions()) {
      if (cv && cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
          Services::ClientConfig::ClientReadinessEvaluator::
              validateClientFilesForLoad(*cv, data_root)) {
        if (!version || cv->isDefault() ||
            cv->getVersion() > version->getVersion()) {
          version = cv;
        }
      }
    }
  }
  if (!version && (!is_protobuf_map || otb_minor != 0 ||
                   header.version.client_version_major != 0)) {
    version = version_registry_.findBestMatch(
        otb_minor, header.version.client_version_major);
  }
  if (version) {
    current_client_index = version->getIndex();
    spdlog::info("Auto-detected client index {} (version {}) for OTB {}.{}",
                 current_client_index, version->getVersion(), otb_minor,
                 header.version.client_version_major);
    return true;
  }

  if (otb_minor == 0) {
    spdlog::warn("OTB minor version 0 (ancient map). Please select a 7.x "
                 "client version.");
    error_out = "Ancient map format (OTB minor 0). Please select client "
                "version manually (e.g., 760 or 770).";
  } else {
    error_out = "Cannot find client version for OTB minor version: " +
                std::to_string(otb_minor);
  }
  spdlog::error("{}", error_out);
  return false;
}

std::optional<ClientDataWorkerRequest>
MapClientDataSynchronizer::buildWorkerRequest(
    uint32_t client_index, const std::filesystem::path &pending_path,
    std::optional<Domain::ItemDataSource> source_override,
    bool ignore_signatures, std::string &error_out) const {
  auto *version_info = version_registry_.getVersion(client_index);
  if (!version_info) {
    error_out = std::format(
        "Client profile #{} was not found in the client registry.",
        client_index);
    spdlog::error("{}", error_out);
    return std::nullopt;
  }

  const auto &storage_paths = version_registry_.getStoragePaths();
  const auto data_root = storage_paths.getBundledDataDir();
  std::filesystem::path version_data_path;
  if (!version_info->getDataDirectory().empty()) {
    version_data_path = storage_paths.resolveVersionDataDir(
        Utils::toUtf8Path(version_info->getDataDirectory()));
  }
  if (version_data_path.empty()) {
    version_data_path = version_info->resolveDataPath(data_root);
  }

  ClientDataWorkerRequest req;
  req.client_index = client_index;
  req.version_info = *version_info;
  req.effective_source = source_override.value_or(version_info->getDataSource());
  req.pending_path = pending_path;
  req.data_root = data_root;
  req.version_data_path = std::move(version_data_path);
  req.ignore_signatures = ignore_signatures;
  return req;
}

ClientDataLoadOutput MapClientDataSynchronizer::commitWorkerOutput(
    ClientDataWorkerOutput worker_output,
    const Domain::ClientVersion &version_info) const {
  ClientDataLoadOutput output;
  output.cancelled = worker_output.cancelled;
  if (!worker_output.success || !worker_output.client_data) {
    output.error = worker_output.error.empty() ? "Failed to load client data."
                                               : std::move(worker_output.error);
    return output;
  }

  auto client_data = std::move(worker_output.client_data);

  brush_registry_.setClientDataService(client_data.get());
  tileset_service_.setClientDataService(client_data.get());

  if (!worker_output.materials_populated) {
    (void)loadMaterialsAndOverrides(*client_data, version_info, worker_output,
                                    /*precleared=*/false, {}, {});
    syncBrushAndCreatureBindings(*client_data);
    client_data->getMutableItemDefinitionStore().sealCatalog();
  }

  // Sprite streaming initializes cleanly here; GPU atlas & LUT attach on
  // SessionWiringService::wireResources() -> setGpuDevice() (no wasted pre-GPU
  // sprite preloading or dead atlas warmup).
  auto sprite_manager = std::make_unique<Services::SpriteManager>(
      client_data->getSpriteSource(), version_info.isTransparent());
  sprite_manager->initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);

  spdlog::info("Client data loaded: {} items, {} sprites",
               worker_output.item_count, worker_output.sprite_count);

  output.client_data = std::move(client_data);
  output.sprite_manager = std::move(sprite_manager);
  output.success = true;
  return output;
}

} // namespace MapEditor::AppLogic
