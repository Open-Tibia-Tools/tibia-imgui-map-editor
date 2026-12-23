#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include <algorithm>
#include <cctype>
#include <climits>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace Services {

namespace {

std::string toLowerStr(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return s;
}

bool isFilePresent(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::exists(p, ec) && !std::filesystem::is_directory(p, ec);
}

std::filesystem::path resolveProtobufCatalog(const Domain::ClientVersion &cv,
                                             const std::filesystem::path &client_path) {
  const auto cat = cv.getCatalogPath();
  if (isFilePresent(cat) && toLowerStr(cat.extension().string()) == ".json") {
    return cat;
  }
  const auto spr = cv.getSprPath();
  if (isFilePresent(spr) && toLowerStr(spr.extension().string()) == ".json") {
    return spr;
  }
  const auto dat = cv.getDatPath();
  if (!dat.empty()) {
    const auto sibling = dat.parent_path() / "catalog-content.json";
    if (isFilePresent(sibling)) {
      return sibling;
    }
  }
  for (const auto &cand : {client_path / "assets" / "catalog-content.json",
                           client_path / "catalog-content.json"}) {
    if (isFilePresent(cand)) {
      return cand;
    }
  }
  return {};
}

const char *dataSourceLabel(Domain::ItemDataSource src) {
  switch (src) {
  case Domain::ItemDataSource::SRV:
    return "SRV";
  case Domain::ItemDataSource::DAT:
    return "DAT-only";
  case Domain::ItemDataSource::Protobuf:
    return "Protobuf";
  case Domain::ItemDataSource::OTB:
  default:
    return "OTB";
  }
}

} // namespace

bool MapLoadingService::loadClientData(
    uint32_t client_index, const std::filesystem::path &pending_path,
    std::optional<Domain::ItemDataSource> source_override,
    bool ignore_signatures) {
  auto *version_info = version_registry_.getVersion(client_index);
  if (!version_info) {
    spdlog::error("Unknown client index: {}", client_index);
    return false;
  }

  spdlog::info("Client index {} (version {}) expected signatures: DAT=0x{:08X} SPR=0x{:08X} OTB={} (ignore_signatures={})",
               client_index, version_info->getVersion(),
               version_info->getDatSignature(), version_info->getSprSignature(),
               version_info->getOtbVersion(), ignore_signatures);

  const auto client_path = version_info->getClientPath();
  const auto effective_source = source_override.value_or(version_info->getDataSource());

  std::filesystem::path final_metadata_path;

  spdlog::info("Checking client files (source mode: {}):", dataSourceLabel(effective_source));

  const auto data_root = StoragePaths::getBundledDataDir();

  if (effective_source == Domain::ItemDataSource::Protobuf) {
    const auto catalog_path = resolveProtobufCatalog(*version_info, client_path);
    spdlog::info("  Catalog: {} -> {}", catalog_path.string(),
                 isFilePresent(catalog_path) ? "EXISTS" : "NOT FOUND");
    if (!isFilePresent(catalog_path)) {
      spdlog::error("Protobuf catalog-content.json not found for index {} in '{}'",
                    client_index, client_path.string());
      return false;
    }
  } else {
    const auto metadata_path =
        version_info->getItemMetadataPath(effective_source, data_root);
    const std::string default_meta_name =
        (effective_source == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
    const std::string metadata_filename =
        metadata_path.empty() ? default_meta_name : metadata_path.filename().string();
    const auto metadata_fallback_path =
        data_root.empty() ? (std::filesystem::current_path() / "data" / metadata_filename)
                          : (data_root / metadata_filename);

    auto dat_path = version_info->getResolvedDatPath();
    if (dat_path.empty()) {
      dat_path = version_info->getDatPath();
    }
    auto spr_path = version_info->getResolvedSprPath();
    if (spr_path.empty()) {
      spr_path = version_info->getSprPath();
    }

    spdlog::info("  DAT: {} -> {}", dat_path.string(),
                 isFilePresent(dat_path) ? "EXISTS" : "NOT FOUND");
    spdlog::info("  SPR: {} -> {}", spr_path.string(),
                 isFilePresent(spr_path) ? "EXISTS" : "NOT FOUND");

    bool valid = isFilePresent(dat_path) && isFilePresent(spr_path);
    if (effective_source != Domain::ItemDataSource::DAT) {
      spdlog::info("  Metadata ({}): {} -> {}", metadata_filename, metadata_path.string(),
                   isFilePresent(metadata_path) ? "EXISTS" : "NOT FOUND");
      if (!isFilePresent(metadata_path) && !isFilePresent(metadata_fallback_path)) {
        valid = false;
      } else {
        final_metadata_path = isFilePresent(metadata_path) ? metadata_path : metadata_fallback_path;
      }
    }

    if (!valid) {
      std::string missing_list;
      if (!isFilePresent(dat_path)) missing_list += " Tibia.dat";
      if (!isFilePresent(spr_path)) missing_list += " Tibia.spr";
      if (effective_source != Domain::ItemDataSource::DAT && final_metadata_path.empty()) {
        missing_list += " " + metadata_filename;
      }
      spdlog::error("Client files not found for index {} in path '{}'. Missing:{}",
                    client_index, client_path.string(), missing_list);
      return false;
    }
  }

  if (!client_data_service_) {
    client_data_service_ = std::make_unique<Services::ClientDataService>();
  }

  auto result = client_data_service_->load(
      client_path, final_metadata_path, *version_info,
      effective_source,
      [](int percent, const std::string &status) {
        spdlog::info("Loading: {}% - {}", percent, status);
      },
      ignore_signatures);

  if (!result.success) {
    spdlog::error("Failed to load client data: {}", result.error);
    return false;
  }

  const auto map_dir = pending_path.empty()
                           ? std::filesystem::path()
                           : (effective_source == Domain::ItemDataSource::SRV)
                                 ? pending_path
                                 : pending_path.parent_path();

  std::filesystem::path version_data_path;
  if (!version_info->getDataDirectory().empty()) {
    version_data_path = StoragePaths::resolveVersionDataDir(version_info->getDataDirectory());
  }
  if (version_data_path.empty()) {
    version_data_path = version_info->resolveDataPath(data_root);
  }

  if (!tryLoadCreatures(map_dir, client_path, version_data_path)) {
    spdlog::warn("No creature data loaded. Spawns may look incorrect.");
  }
  if (!tryLoadItems(map_dir, client_path, version_data_path,
                    version_info->getCustomItemsXmlPath())) {
    spdlog::warn("No items.xml loaded. Item names may be missing.");
  }
  for (const std::filesystem::path &cand : {
           map_dir.empty() ? std::filesystem::path() : (map_dir / "mounts.xml"),
           version_data_path.empty() ? std::filesystem::path() : (version_data_path / "mounts.xml"),
           data_root.empty() ? std::filesystem::path() : (data_root / "mounts.xml"),
           std::filesystem::current_path() / "data" / "mounts.xml"}) {
    if (isFilePresent(cand)) {
      client_data_service_->loadMountData(cand);
      break;
    }
  }

  brush_registry_.setClientDataService(client_data_service_.get());
  tileset_service_.setClientDataService(client_data_service_.get());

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

  if (client_data_service_) {
    for (const auto *brush : brush_registry_.getAllBrushes()) {
      if (const auto *wall_brush =
              dynamic_cast<const MapEditor::Brushes::WallBrush *>(brush);
          wall_brush &&
          wall_brush->getType() == MapEditor::Brushes::BrushType::Wall) {
        wall_brush->forEachDoorTogglePair([&](uint16_t from_id, uint16_t to_id) {
          client_data_service_->registerDoorToggleMapping(from_id, to_id);
        });
        std::vector<uint16_t> owned_wall_ids;
        wall_brush->collectOwnedItemIds(owned_wall_ids);
        for (const uint16_t wid : owned_wall_ids) {
          if (const auto align = wall_brush->getAlignmentForItem(wid)) {
            uint8_t fb = 0u;
            if (*align == MapEditor::Brushes::WallAlign::Horizontal ||
                *align == MapEditor::Brushes::WallAlign::SouthT ||
                *align == MapEditor::Brushes::WallAlign::NorthT) {
              fb = 1u;
            } else if (*align == MapEditor::Brushes::WallAlign::Vertical ||
                       *align == MapEditor::Brushes::WallAlign::WestT ||
                       *align == MapEditor::Brushes::WallAlign::EastT) {
              fb = 2u;
            }
            if (fb != 0u) {
              client_data_service_->registerWallHookFallback(wid, fb);
            }
          }
        }
      }
    }
    for (const auto &creature : client_data_service_->getCreatures()) {
      if (!creature) continue;
      auto *existingBrush =
          brush_registry_.getBrushForCreature(creature->name, creature->is_npc);
      if (!existingBrush) {
        auto brush = std::make_unique<MapEditor::Brushes::CreatureBrush>(
            creature->name, creature->outfit, creature->is_npc);
        existingBrush = brush.get();
        brush_registry_.addBrush(std::move(brush));
      }
      brush_registry_.registerCreatureBinding(creature->name, existingBrush,
                                              creature->is_npc);
    }
  }

  sprite_manager_ = std::make_unique<Services::SpriteManager>(
      client_data_service_->getSpriteSource(), version_info->isTransparent());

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
      if (pos.x < min_x) min_x = pos.x;
      if (pos.y < min_y) min_y = pos.y;
      if (pos.x > max_x) max_x = pos.x;
      if (pos.y > max_y) max_y = pos.y;
      if (!found_tile && pos.z == 7) {
        first_tile_pos = pos;
        found_tile = true;
      }
    }
  });

  spdlog::info("Map bounds: X=[{},{}], Y=[{},{}], checked {} tiles", min_x,
               max_x, min_y, max_y, tiles_checked);

  if (found_tile) {
    return first_tile_pos;
  }
  if (tiles_checked == 0) {
    return Domain::Position(0, 0, 7);
  }
  return Domain::Position((min_x + max_x) / 2, (min_y + max_y) / 2, 7);
}

} // namespace Services
} // namespace MapEditor
