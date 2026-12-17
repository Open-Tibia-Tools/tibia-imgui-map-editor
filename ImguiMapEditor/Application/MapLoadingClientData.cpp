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
