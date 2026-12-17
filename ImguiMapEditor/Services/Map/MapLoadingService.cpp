#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SecReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/WaypointXmlReader.h"
#include "Services/TilesetService.h"
#include <climits>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

MapLoadingService::MapLoadingService(ClientVersionRegistry &version_registry,
                                     ViewSettings &view_settings,
                                     ::MapEditor::Brushes::BrushRegistry &brush_registry,
                                     TilesetService &tileset_service,
                                     const OtbmSettings &otbm_settings)
    : version_registry_(version_registry), view_settings_(view_settings),
      brush_registry_(brush_registry), tileset_service_(tileset_service),
      otbm_settings_(otbm_settings) {}

MapLoadingResult
MapLoadingService::loadMap(const std::filesystem::path &path,
                           uint32_t &current_client_index,
                           const std::filesystem::path &pending_path) {
  MapLoadingResult result;
  spdlog::info("Loading map: {}", path.string());

  // First, read OTBM header to get version info
  auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    result.error = header.error;
    spdlog::error("Failed to read map header: {}", header.error);
    return result;
  }

  // The OTBM stores OTB minor version, not client version directly
  uint32_t otb_minor = header.version.client_version_minor;
  spdlog::info("Map OTB minor version: {}", otb_minor);

  // If user already selected a client, use that; otherwise auto-detect
  if (current_client_index == 0) {
    auto *version = version_registry_.findBestMatch(otb_minor, header.version.client_version_major);
    if (version) {
      current_client_index = version->getIndex();
      spdlog::info("Auto-detected client index {} (version {}) for OTB {}.{}",
                   current_client_index, version->getVersion(), otb_minor,
                   header.version.client_version_major);
    } else {
      // OTB minor 0 is common for ancient 7.x maps - don't fail, just warn
      if (otb_minor == 0) {
        spdlog::warn("OTB minor version 0 (ancient map). Please select a 7.x "
                     "client version.");
        result.error = "Ancient map format (OTB minor 0). Please select client "
                       "version manually (e.g., 760 or 770).";
      } else {
        result.error = "Cannot find client version for OTB minor version: " +
                       std::to_string(otb_minor);
      }
      spdlog::error("{}", result.error);
      return result;
    }
  } else {
    spdlog::info("Using user-selected client index: {}", current_client_index);
  }

  // Load client data
  if (!loadClientData(current_client_index, pending_path)) {
    result.error = "Failed to load client data";
    return result;
  }

  // Create map and load OTBM - map is now owned by result
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(
      path, client_data_service_ ? &client_data_service_->getItemDefinitionStore() : nullptr,
      [](int percent, const std::string &status) {
        spdlog::debug("Map load: {}% - {}", percent, status);
      });

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    spdlog::error("Failed to load map: {}", otbm_result.error);
    return result;
  }

  // Take ownership of the loaded map
  current_map_ = std::move(otbm_result.map);

  // Copy version info from OTBM result to map for saving
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  if (auto *cv = version_registry_.getVersion(current_client_index)) {
    map_version.client_version = cv->getVersion();
  }
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  current_map_->setVersion(map_version);

  current_map_->setFilename(path.string());
  current_map_->setName(path.stem().string());

  // Load Spawns (-spawn.xml)
  std::filesystem::path spawn_path =
      path.parent_path() / (path.stem().string() + "-spawn.xml");
  IO::SpawnXmlReader::read(spawn_path, *current_map_);

  // Load Houses (-house.xml)
  std::filesystem::path house_path =
      path.parent_path() / (path.stem().string() + "-house.xml");
  IO::HouseXmlReader::read(house_path, *current_map_);

  // Load Waypoints — conditional on OTBM preference
  loadWaypoints(path, *current_map_);

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached =
        client_data_service_->optimizeItemSprites(*sprite_manager_, true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  spdlog::info("Map loaded: {} tiles, version {}", otbm_result.tile_count,
               otbm_result.version.client_version);

  // Find camera center before transferring ownership
  result.camera_center = findCameraCenter();

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.map = std::move(current_map_);
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  // Architecture trace: show what MapLoadingService returns (NO renderer!)
  spdlog::info("[MapLoadingService] Returning result:");
  spdlog::info("  - map: {} (tiles: {})", result.map ? "valid" : "null",
               result.map ? result.map->getTileCount() : 0);
  spdlog::info("  - client_data: {}", result.client_data ? "valid" : "null");
  spdlog::info("  - sprite_manager: {}",
               result.sprite_manager ? "valid" : "null");
  spdlog::info(
      "  - renderer: NOT INCLUDED (created by RenderingManager factory)");
  spdlog::info("  - camera_center: ({},{},{})", result.camera_center.x,
               result.camera_center.y, result.camera_center.z);

  result.success = true;
  return result;
}

MapLoadingResult MapLoadingService::loadMapWithExistingClientData(
    const std::filesystem::path &path,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  MapLoadingResult result;

  if (!existing_client_data) {
    result.error = "Existing client data is required";
    return result;
  }

  spdlog::info("Loading map with existing client data: {}", path.string());

  // Read OTBM header to get version info (for logging)
  auto header = IO::OtbmReader::readHeader(path);
  if (!header.success) {
    result.error = header.error;
    spdlog::error("Failed to read map header: {}", header.error);
    return result;
  }

  spdlog::info("OTBM v{}, size {}x{}, client version {}.{}",
               header.version.otbm_version, header.version.width,
               header.version.height, header.version.client_version_major,
               header.version.client_version_minor);

  // Load OTBM using the EXISTING client data - items get correct ItemType
  // pointers
  IO::OtbmReadResult otbm_result = IO::OtbmReader::read(
      path, existing_client_data ? &existing_client_data->getItemDefinitionStore() : nullptr, [](int percent, const std::string &status) {
        spdlog::debug("Map load: {}% - {}", percent, status);
      });

  if (!otbm_result.success) {
    result.error = otbm_result.error;
    spdlog::error("Failed to load map: {}", otbm_result.error);
    return result;
  }

  // Take ownership of the loaded map
  auto loaded_map = std::move(otbm_result.map);

  // Set map metadata
  loaded_map->setFilename(path.string());
  loaded_map->setName(path.stem().string());

  // Copy version info from OTBM result to map for saving
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = otbm_result.version.otbm_version;
  map_version.client_version = otbm_result.version.client_version;
  map_version.items_major_version = otbm_result.version.client_version_major;
  map_version.items_minor_version = otbm_result.version.client_version_minor;
  loaded_map->setVersion(map_version);

  // Load Spawns (-spawn.xml)
  std::filesystem::path spawn_path =
      path.parent_path() / (path.stem().string() + "-spawn.xml");
  IO::SpawnXmlReader::read(spawn_path, *loaded_map);

  // Load Houses (-house.xml)
  std::filesystem::path house_path =
      path.parent_path() / (path.stem().string() + "-house.xml");
  IO::HouseXmlReader::read(house_path, *loaded_map);

  // Load Waypoints — conditional on OTBM preference
  loadWaypoints(path, *loaded_map);

  spdlog::info("Map loaded: {} tiles, version {}", otbm_result.tile_count,
               otbm_result.version.client_version);

  // Find camera center
  current_map_ = std::move(loaded_map);
  result.camera_center = findCameraCenter();

  // Transfer map to result - client_data and sprite_manager stay null
  // (caller reuses existing ones)
  result.map = std::move(current_map_);
  // result.client_data = nullptr (intentionally)
  // result.sprite_manager = nullptr (intentionally)

  spdlog::info("[MapLoadingService::loadMapWithExistingClientData] Returning:");
  spdlog::info("  - map: valid (tiles: {})", result.map->getTileCount());
  spdlog::info("  - client_data: null (using existing)");
  spdlog::info("  - sprite_manager: null (using existing)");
  spdlog::info("  - camera_center: ({},{},{})", result.camera_center.x,
               result.camera_center.y, result.camera_center.z);

  result.success = true;
  return result;
}

MapLoadingResult
MapLoadingService::loadSecMapCore(const std::filesystem::path &directory,
                                  Services::ClientDataService &client_data) {
  MapLoadingResult result;

  current_map_ = std::make_unique<Domain::ChunkedMap>();

  IO::SecResult sec_result = IO::SecReader::read(
      directory, *current_map_, &client_data.getItemDefinitionStore(),
      [](int percent, const std::string &status) {
        spdlog::debug("SEC load: {}% - {}", percent, status);
      });

  if (!sec_result.success) {
    result.error = sec_result.error;
    spdlog::error("Failed to load SEC map: {}", sec_result.error);
    current_map_.reset();
    return result;
  }

  current_map_->setName(directory.filename().string());

  result.camera_center = findCameraCenter();
  result.map = std::move(current_map_);
  result.success = true;
  return result;
}

MapLoadingResult MapLoadingService::loadSecMapWithExistingClientData(
    const std::filesystem::path &directory,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  if (!existing_client_data || !existing_sprite_manager) {
    spdlog::error("loadSecMapWithExistingClientData failed: "
                  "existing_client_data={}, existing_sprite_manager={}",
                  static_cast<const void*>(existing_client_data),
                  static_cast<const void*>(existing_sprite_manager));
    MapLoadingResult result;
    result.error = "Existing client data and sprite manager are required";
    return result;
  }

  spdlog::info("Loading SEC map with existing client data: {}", directory.string());

  auto result = loadSecMapCore(directory, *existing_client_data);

  if (result.success) {
    Domain::ChunkedMap::MapVersion map_version;
    map_version.otbm_version = 1;
    map_version.client_version = existing_client_data->getClientVersion();
    map_version.items_major_version = 0;
    map_version.items_minor_version = 0;
    result.map->setVersion(map_version);
  }

  return result;
}

MapLoadingResult
MapLoadingService::loadSecMap(const std::filesystem::path &directory,
                              uint32_t current_client_index) {
  MapLoadingResult result;
  spdlog::info("Loading SEC map from: {}", directory.string());

  if (current_client_index == 0) {
    result.error =
        "Client version must be specified for SEC maps (no auto-detect)";
    return result;
  }

  // Load client data first - force SRV for SEC maps
  if (!loadClientData(current_client_index, directory, Domain::ItemDataSource::SRV)) {
    result.error = "Failed to load client data. SEC maps require items.srv.";
    return result;
  }

  // Verify items.srv was loaded (SEC requires server IDs)
  if (!client_data_service_ || !client_data_service_->hasServerIdSupport()) {
    result.error = "SEC maps require items.srv for server ID lookup";
    spdlog::error("{}", result.error);
    return result;
  }

  // Create map and load SEC
  result = loadSecMapCore(directory, *client_data_service_);

  if (!result.success) {
    client_data_service_.reset();
    sprite_manager_.reset();
    return result;
  }

  // Set map version info with actual client version
  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = 1;
  if (auto *cv = version_registry_.getVersion(current_client_index)) {
    map_version.client_version = cv->getVersion();
  }
  map_version.items_major_version = 0;
  map_version.items_minor_version = 0;
  result.map->setVersion(map_version);

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached =
        client_data_service_->optimizeItemSprites(*sprite_manager_, true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  return result;
}

MapLoadingResult MapLoadingService::createNewMap(const NewMapConfig &config,
                                                 uint32_t current_client_index) {
  MapLoadingResult result;

  spdlog::info("Creating new map: {} ({}x{})", config.map_name,
               config.map_width, config.map_height);

  // Load client data first
  if (!loadClientData(current_client_index, {})) {
    result.error = "Failed to load client data";
    return result;
  }

  current_map_ = std::make_unique<Domain::ChunkedMap>();
  current_map_->createNew(config.map_width, config.map_height,
                          current_client_index, config.otbm_version,
                          config.items_major, config.items_minor,
                          config.description);
  current_map_->setName(config.map_name);

  // Set full version info from ClientVersion registry
  // This ensures items_major_version and items_minor_version are properly set
  // for saving
  auto *version_info = version_registry_.getVersion(current_client_index);
  if (version_info) {
    Domain::ChunkedMap::MapVersion map_version;
    map_version.otbm_version = config.otbm_version;
    map_version.client_version = version_info->getVersion();
    map_version.items_major_version = config.items_major ? config.items_major : version_info->getOtbMajor();
    map_version.items_minor_version = config.items_minor ? config.items_minor : version_info->getOtbVersion();
    current_map_->setVersion(map_version);
    spdlog::info("New map version set: OTBM v{}, client {}, items {}.{}",
                 map_version.otbm_version, map_version.client_version,
                 map_version.items_major_version,
                 map_version.items_minor_version);
  }

  // Cache sprites for performance
  if (client_data_service_ && sprite_manager_) {
    size_t cached =
        client_data_service_->optimizeItemSprites(*sprite_manager_, true);
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }

  // Transfer ownership of resources to result
  // NOTE: Renderer is NOT transferred - caller uses
  // RenderingManager::createRenderer()
  result.map = std::move(current_map_);
  result.client_data = std::move(client_data_service_);
  result.sprite_manager = std::move(sprite_manager_);

  result.success = true;
  result.camera_center = Domain::Position(
      static_cast<int32_t>(config.map_width / 2),
      static_cast<int32_t>(config.map_height / 2), 7);
  return result;
}

MapLoadingResult MapLoadingService::createNewMapWithExistingClientData(
    const NewMapConfig &config,
    Services::ClientDataService *existing_client_data,
    Services::SpriteManager *existing_sprite_manager) {
  MapLoadingResult result;

  spdlog::info("Creating new map with existing client data: {} ({}x{})",
               config.map_name, config.map_width, config.map_height);

  current_map_ = std::make_unique<Domain::ChunkedMap>();
  uint32_t client_ver = existing_client_data ? existing_client_data->getClientVersion() : 0;
  current_map_->createNew(config.map_width, config.map_height, client_ver,
                          config.otbm_version, config.items_major,
                          config.items_minor, config.description);
  current_map_->setName(config.map_name);

  Domain::ChunkedMap::MapVersion map_version;
  map_version.otbm_version = config.otbm_version;
  map_version.client_version = client_ver;
  map_version.items_major_version = config.items_major;
  map_version.items_minor_version = config.items_minor;

  // Normalize: fall back to registry values if config provides zero
  if (!map_version.items_major_version || !map_version.items_minor_version) {
    if (auto *cv = version_registry_.findBestByVersion(client_ver)) {
      if (!map_version.items_major_version) map_version.items_major_version = cv->getOtbMajor();
      if (!map_version.items_minor_version) map_version.items_minor_version = cv->getOtbVersion();
    }
  }
  current_map_->setVersion(map_version);

  // Cache sprites for performance using existing sprite manager
  if (existing_client_data && existing_sprite_manager) {
    existing_client_data->optimizeItemSprites(*existing_sprite_manager, true);
  }

  result.map = std::move(current_map_);
  result.success = true;
  result.camera_center = Domain::Position(
      static_cast<int32_t>(config.map_width / 2),
      static_cast<int32_t>(config.map_height / 2), 7);
  return result;
}

bool MapLoadingService::loadClientData(
    uint32_t client_index, const std::filesystem::path &pending_path,
    std::optional<Domain::ItemDataSource> source_override) {
  // Get client version info by index
  auto *version_info = version_registry_.getVersion(client_index);
  if (!version_info) {
    spdlog::error("Unknown client index: {}", client_index);
    return false;
  }

  // Log expected signatures
  spdlog::info("Client index {} (version {}) expected signatures:", client_index,
               version_info->getVersion());
  spdlog::info("  Expected DAT signature: 0x{:08X}",
               version_info->getDatSignature());
  spdlog::info("  Expected SPR signature: 0x{:08X}",
               version_info->getSprSignature());
  spdlog::info("  Expected OTB version: {}", version_info->getOtbVersion());

  auto client_path = version_info->getClientPath();
  auto effective_source = source_override.value_or(version_info->getDataSource());

  // Use the configured metadata path (honors custom_items_db_path_ override)
  auto metadata_path = version_info->getItemMetadataPath();
  auto metadata_filename = metadata_path.filename().string();
  auto metadata_fallback_path = std::filesystem::current_path() / "data" / metadata_filename;

  auto dat_path = version_info->getDatPath();
  auto spr_path = version_info->getSprPath();

  spdlog::info("Checking client files (source mode: {}):",
               (effective_source == Domain::ItemDataSource::SRV) ? "SRV" :
               ((effective_source == Domain::ItemDataSource::DAT) ? "DAT-only" : "OTB"));
  spdlog::info("  DAT: {} -> {}", dat_path.string(),
               std::filesystem::exists(dat_path) ? "EXISTS" : "NOT FOUND");
  spdlog::info("  SPR: {} -> {}", spr_path.string(),
               std::filesystem::exists(spr_path) ? "EXISTS" : "NOT FOUND");

  if (effective_source != Domain::ItemDataSource::DAT) {
      spdlog::info("  Metadata ({}): {} -> {}", metadata_filename, metadata_path.string(),
                   std::filesystem::exists(metadata_path) ? "EXISTS" : "NOT FOUND");
  }

  // Validate required files exist
  bool valid = true;
  if (dat_path.empty() || spr_path.empty() ||
      !std::filesystem::exists(dat_path) || !std::filesystem::exists(spr_path)) {
      valid = false;
  } else if (effective_source != Domain::ItemDataSource::DAT) {
      if ((metadata_path.empty() || !std::filesystem::exists(metadata_path)) &&
          (metadata_fallback_path.empty() || !std::filesystem::exists(metadata_fallback_path))) {
          valid = false;
      }
  }

  if (!valid) {
    std::string missing_list;
    if (!std::filesystem::exists(dat_path)) missing_list += " Tibia.dat";
    if (!std::filesystem::exists(spr_path)) missing_list += " Tibia.spr";
    if (effective_source != Domain::ItemDataSource::DAT) {
        if (!std::filesystem::exists(metadata_path) &&
            !std::filesystem::exists(metadata_fallback_path)) {
            missing_list += " " + std::string(metadata_filename);
        }
    }
    spdlog::error(
        "Client files not found for index {} in path '{}'. Missing:{}",
        client_index, client_path.string(), missing_list);
    return false;
  }

  // Create client data service if needed
  if (!client_data_service_) {
    client_data_service_ = std::make_unique<Services::ClientDataService>();
  }

  // Resolve final metadata path
  std::filesystem::path final_metadata_path;
  if (effective_source != Domain::ItemDataSource::DAT) {
      final_metadata_path = metadata_path;
      if (!std::filesystem::exists(final_metadata_path)) {
          final_metadata_path = metadata_fallback_path;
          spdlog::info("Using metadata from editor data directory: {}", final_metadata_path.string());
      }
  }

  // Load client data
  auto result = client_data_service_->load(
      client_path, final_metadata_path, *version_info,
      effective_source,
      [](int percent, const std::string &status) {
        spdlog::info("Loading: {}% - {}", percent, status);
      });

  if (!result.success) {
    spdlog::error("Failed to load client data: {}", result.error);
    return false;
  }

  auto map_dir = pending_path.empty()
                     ? std::filesystem::path()
                     : (effective_source == Domain::ItemDataSource::SRV)
                           ? pending_path
                           : pending_path.parent_path();

  // Resolve version data path once — used for creatures, items, tilesets, palettes
  const std::filesystem::path version_data_path = version_info->resolveDataPath();

  if (!tryLoadCreatures(map_dir, client_path, version_data_path)) {
    spdlog::warn("No creature data loaded. Spawns may look incorrect.");
  }

  if (!tryLoadItems(map_dir, client_path, version_data_path)) {
    spdlog::warn("No items.xml loaded. Item names may be missing.");
  }

  brush_registry_.setClientDataService(client_data_service_.get());
  tileset_service_.setClientDataService(client_data_service_.get());

  // Load tilesets, palettes, brushes from version data directory
  // NOTE: loadMaterials clears the brush registry, so creature brush
  // registration must happen AFTER this block.
  if (version_data_path.empty()) {
    spdlog::warn("Data directory '{}' not found. Skipping materials/tilesets/palettes loading.",
                 version_info->getDataDirectory());
  } else {
    spdlog::info("Loading materials from: {}", version_data_path.string());
    bool tilesets_loaded = tileset_service_.loadMaterials(version_data_path);
    if (!tilesets_loaded) {
      spdlog::warn("materials.xml not found in '{}'. Falling back to direct loading.",
                   version_data_path.string());
      tilesets_loaded = tileset_service_.loadTilesets(version_data_path);
      if (!tilesets_loaded) {
        spdlog::warn("No tilesets found in '{}'.", version_data_path.string());
      }
      if (!tileset_service_.loadPalettes(version_data_path)) {
        spdlog::warn("No palettes found in '{}'.", version_data_path.string());
      }
    }
  }

  // Register creature brushes AFTER materials loading (which clears the
  // brush registry). This ensures creature brushes and their bindings
  // persist and are available for tileset/palette resolution.
  if (client_data_service_) {
    for (const auto &creature : client_data_service_->getCreatures()) {
      if (!creature) {
        continue;
      }

      auto *existingBrush = brush_registry_.getBrushForCreature(creature->name);
      if (!existingBrush) {
        auto brush = std::make_unique<MapEditor::Brushes::CreatureBrush>(
            creature->name, creature->outfit);
        existingBrush = brush.get();
        brush_registry_.addBrush(std::move(brush));
      }
      brush_registry_.registerCreatureBinding(creature->name, existingBrush);
    }
  }

  // Create sprite manager with the loaded sprites
  sprite_manager_ = std::make_unique<Services::SpriteManager>(
      client_data_service_->getSpriteReader(), version_info->isTransparent());

  // Initialize SpriteManager (async loading and GPU resources)
  // This must be done here (on main thread) to ensure service is ready for
  // renderers
  sprite_manager_->initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  (void)sprite_manager_->getAtlasManager().getWhitePixel();
  (void)sprite_manager_->getInvalidItemPlaceholder();
  sprite_manager_->syncLUTWithAtlas();

  spdlog::info("Client data loaded: {} items, {} sprites", result.item_count,
               result.sprite_count);

  return true;
}

Domain::Position MapLoadingService::findCameraCenter() const {
  Domain::Position first_tile_pos(0, 0, 7);
  bool found_tile = false;
  int min_x = INT_MAX, min_y = INT_MAX, max_x = 0, max_y = 0;
  int tiles_checked = 0;

  current_map_->forEachTileMutable([&](Domain::Tile *tile) {
    if (tile) {
      auto pos = tile->getPosition();
      tiles_checked++;

      if (pos.x < min_x)
        min_x = pos.x;
      if (pos.y < min_y)
        min_y = pos.y;
      if (pos.x > max_x)
        max_x = pos.x;
      if (pos.y > max_y)
        max_y = pos.y;

      if (!found_tile && pos.z == 7) {
        first_tile_pos = pos;
        found_tile = true;
      }
    }
  });

  spdlog::info("Map bounds: X=[{},{}], Y=[{},{}], checked {} tiles", min_x,
               max_x, min_y, max_y, tiles_checked);

  if (found_tile) {
    spdlog::info("Centering camera on first tile at ({},{},{})",
                 first_tile_pos.x, first_tile_pos.y, first_tile_pos.z);
    return first_tile_pos;
  } else {
    int center_x = (min_x + max_x) / 2;
    int center_y = (min_y + max_y) / 2;
    spdlog::info("No ground tiles found, centering on bounds center ({},{},7)",
                 center_x, center_y);
    return Domain::Position(center_x, center_y, 7);
  }
}

bool MapLoadingService::tryLoadCreatures(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path) {
  const auto load = [this](const std::filesystem::path &path) {
    return client_data_service_->loadCreatureData(path);
  };

  if (tryLoadResource("creatures.xml", map_dir, client_path, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("creatures") / "creatures.xml",
                         map_dir, client_path, load)) {
    return true;
  }
  // Try version-specific data folder
  if (!version_data_path.empty()) {
    auto version_file = version_data_path / "creatures" / "creatures.xml";
    if (std::filesystem::exists(version_file) && load(version_file)) {
      spdlog::info("Loaded creatures.xml from version data folder");
      return true;
    }
  }
  return false;
}

bool MapLoadingService::tryLoadItems(const std::filesystem::path &map_dir,
                                     const std::filesystem::path &client_path,
                                     const std::filesystem::path &version_data_path) {
  const auto load = [this](const std::filesystem::path &path) {
    return client_data_service_->loadItemData(path);
  };

  if (tryLoadResource("items.xml", map_dir, client_path, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("items") / "items.xml", map_dir,
                         client_path, load)) {
    return true;
  }
  // Try version-specific data folder
  if (!version_data_path.empty()) {
    auto version_file = version_data_path / "items" / "items.xml";
    if (std::filesystem::exists(version_file) && load(version_file)) {
      spdlog::info("Loaded items.xml from version data folder");
      return true;
    }
  }
  return false;
}

void MapLoadingService::loadWaypoints(const std::filesystem::path &otbm_path,
                                       Domain::ChunkedMap &map) {
    auto waypoint_path = otbm_path.parent_path() / (otbm_path.stem().string() + "-waypoints.xml");

    if (otbm_settings_.waypoint_read == Domain::OtbmReadSource::Otbm) {
        if (map.getWaypoints().empty()) {
            if (std::filesystem::exists(waypoint_path)) {
                auto result = IO::WaypointXmlReader::read(waypoint_path, map);
                if (!result.success) {
                    spdlog::warn("XML waypoint fallback failed for {}: {}",
                                 waypoint_path.string(), result.error);
                }
            }
        }
    } else {
        if (std::filesystem::exists(waypoint_path)) {
            map.clearWaypoints();
            auto result = IO::WaypointXmlReader::read(waypoint_path, map);
            if (!result.success) {
                spdlog::warn("XML waypoint load failed for {}: {}",
                             waypoint_path.string(), result.error);
            }
        }
    }
}

} // namespace Services
} // namespace MapEditor
