#include "MapLoadingService.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <climits>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor {
namespace AppLogic {

namespace {

bool hasJsonExtension(const std::filesystem::path &p) {
  return Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(p.extension()), ".json");
}

bool isFilePresent(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::exists(p, ec) && !ec &&
         !std::filesystem::is_directory(p, ec) && !ec;
}

std::filesystem::path safeCurrentPath() {
  std::error_code ec;
  const auto cwd = std::filesystem::current_path(ec);
  return ec ? std::filesystem::path() : cwd;
}

std::filesystem::path resolveProtobufCatalog(const Domain::ClientVersion &cv,
                                             const std::filesystem::path &client_path) {
  const auto cat = cv.getCatalogPath();
  if (isFilePresent(cat) && hasJsonExtension(cat)) {
    return cat;
  }
  const auto spr = cv.getSprPath();
  if (isFilePresent(spr) && hasJsonExtension(spr)) {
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

bool hasAuthoritativeItemsXml(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &custom_items_xml_path) {
  if (!custom_items_xml_path.empty()) {
    return true;
  }
  for (const auto &base_dir : {map_dir, client_path}) {
    if (base_dir.empty()) {
      continue;
    }
    if (isFilePresent(base_dir / "items.xml") ||
        isFilePresent(base_dir / "items" / "items.xml")) {
      return true;
    }
  }
  return false;
}

bool hasAuthoritativeCreatureXml(const std::filesystem::path &map_dir,
                                 const std::filesystem::path &client_path) {
  for (const auto &base_dir : {map_dir, client_path}) {
    if (base_dir.empty()) {
      continue;
    }
    for (const auto &rel : {std::filesystem::path("creatures.xml"),
                            std::filesystem::path("creatures") / "creatures.xml",
                            std::filesystem::path("monsters.xml"),
                            std::filesystem::path("npcs.xml"),
                            std::filesystem::path("creatures") / "monsters.xml",
                            std::filesystem::path("creatures") / "npcs.xml"}) {
      if (isFilePresent(base_dir / rel)) {
        return true;
      }
    }
  }
  return false;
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

bool MapLoadingService::validateClientFiles(
    uint32_t client_index,
    const Domain::ClientVersion &version_info,
    Domain::ItemDataSource effective_source,
    const std::filesystem::path &data_root,
    std::filesystem::path &final_metadata_path_out) const {
  const auto client_path = version_info.getClientPath();
  spdlog::info("Checking client files (source mode: {}):",
               dataSourceLabel(effective_source));

  if (effective_source == Domain::ItemDataSource::Protobuf) {
    const auto catalog_path = resolveProtobufCatalog(version_info, client_path);
    spdlog::info("  Catalog: {} -> {}", Utils::fromUtf8Path(catalog_path),
                 isFilePresent(catalog_path) ? "EXISTS" : "NOT FOUND");
    if (!isFilePresent(catalog_path)) {
      spdlog::error("Protobuf catalog-content.json not found for index {} in '{}'",
                    client_index, Utils::fromUtf8Path(client_path));
      return false;
    }
    return true;
  }

  const auto metadata_path =
      version_info.getItemMetadataPath(effective_source, data_root);
  const std::string default_meta_name =
      (effective_source == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
  const std::string metadata_filename =
      metadata_path.empty() ? default_meta_name
                            : Utils::fromUtf8Path(metadata_path.filename());
  const auto metadata_fallback_path =
      data_root.empty() ? (safeCurrentPath() / "data" / metadata_filename)
                        : (data_root / metadata_filename);

  auto dat_path = version_info.getResolvedDatPath();
  if (dat_path.empty()) {
    dat_path = version_info.getDatPath();
  }
  auto spr_path = version_info.getResolvedSprPath();
  if (spr_path.empty()) {
    spr_path = version_info.getSprPath();
  }

  spdlog::info("  DAT: {} -> {}", Utils::fromUtf8Path(dat_path),
               isFilePresent(dat_path) ? "EXISTS" : "NOT FOUND");
  spdlog::info("  SPR: {} -> {}", Utils::fromUtf8Path(spr_path),
               isFilePresent(spr_path) ? "EXISTS" : "NOT FOUND");

  const bool has_explicit_custom_db =
      !version_info.getCustomItemsDbPath().empty();

  bool valid = isFilePresent(dat_path) && isFilePresent(spr_path);
  if (effective_source != Domain::ItemDataSource::DAT) {
    spdlog::info("  Metadata ({}): {} -> {}", metadata_filename,
                 Utils::fromUtf8Path(metadata_path),
                 isFilePresent(metadata_path) ? "EXISTS" : "NOT FOUND");
    if (isFilePresent(metadata_path)) {
      final_metadata_path_out = metadata_path;
    } else if (!has_explicit_custom_db &&
               isFilePresent(metadata_fallback_path)) {
      final_metadata_path_out = metadata_fallback_path;
    } else {
      if (has_explicit_custom_db) {
        spdlog::error(
            "Configured custom metadata path '{}' does not exist "
            "(refusing to fall back to bundled defaults).",
            Utils::fromUtf8Path(metadata_path));
      }
      valid = false;
    }
  }

  if (!valid) {
    std::string missing_list;
    if (!isFilePresent(dat_path)) missing_list += " Tibia.dat";
    if (!isFilePresent(spr_path)) missing_list += " Tibia.spr";
    if (effective_source != Domain::ItemDataSource::DAT &&
        final_metadata_path_out.empty()) {
      missing_list += " " + metadata_filename;
    }
    spdlog::error("Client files not found for index {} in path '{}'. Missing:{}",
                  client_index, Utils::fromUtf8Path(client_path), missing_list);
    return false;
  }
  return true;
}

void MapLoadingService::loadMaterialsAndOverrides(
    const Domain::ClientVersion &version_info,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &data_root) {
  IO::MaterialsLoadReport materials_report;
  bool items_override_attempted = false;
  bool custom_items_loaded = false;
  const auto custom_items_xml_path = version_info.getCustomItemsXmlPath();
  const bool has_override_items_xml =
      hasAuthoritativeItemsXml(map_dir, client_path, custom_items_xml_path);
  const bool has_override_creatures_xml =
      hasAuthoritativeCreatureXml(map_dir, client_path);

  // Merge custom/override items.xml definitions into ItemDefinitionStore
  // BEFORE tilesets filter item IDs against it; never mix bundled defaults
  // when an explicit user/map/client override exists.
  auto applyItemsBeforeTilesets = [&](bool bundled_items_loaded) {
    if (items_override_attempted) {
      return;
    }
    items_override_attempted = true;
    const std::filesystem::path fallback_items_version_path =
        (bundled_items_loaded || has_override_items_xml)
            ? std::filesystem::path()
            : version_data_path;
    custom_items_loaded = tryLoadItems(map_dir, client_path,
                                       fallback_items_version_path,
                                       custom_items_xml_path);
  };

  if (version_data_path.empty()) {
    spdlog::warn("Data directory '{}' not found. Skipping materials/tilesets/palettes loading.",
                 version_info.getDataDirectory());
  } else {
    spdlog::info("Loading materials from: {}", Utils::fromUtf8Path(version_data_path));
    const Services::MaterialsLoadOptions materials_options{
        .skip_bundled_items = has_override_items_xml,
        .skip_bundled_creatures = has_override_creatures_xml,
    };
    materials_report = tileset_service_.loadMaterials(
        version_data_path,
        [&](const IO::MaterialsLoadReport &partial_report) {
          applyItemsBeforeTilesets(partial_report.loaded_items);
        },
        materials_options);
    if (!materials_report.ok) {
      spdlog::warn("materials.xml not found in '{}'. Falling back to direct loading.",
                   Utils::fromUtf8Path(version_data_path));
      applyItemsBeforeTilesets(false);
      if (!tileset_service_.loadTilesets(version_data_path)) {
        spdlog::warn("No tilesets found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
      if (!tileset_service_.loadPalettes(version_data_path)) {
        spdlog::warn("No palettes found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
    } else {
      if (!materials_report.loaded_tilesets) {
        applyItemsBeforeTilesets(materials_report.loaded_items);
        if (!tileset_service_.loadTilesets(version_data_path)) {
          spdlog::warn("No tilesets found in '{}'.",
                       Utils::fromUtf8Path(version_data_path));
        }
      }
      if (!materials_report.loaded_palettes &&
          !tileset_service_.loadPalettes(version_data_path)) {
        spdlog::warn("No palettes found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
    }
  }

  applyItemsBeforeTilesets(materials_report.loaded_items);
  if (!custom_items_loaded && !materials_report.loaded_items) {
    spdlog::warn("No items.xml loaded. Item names may be missing.");
  }

  // Load creatures from user/map/client paths exclusively when present,
  // falling back to bundled version data only when no override files exist.
  const std::filesystem::path fallback_creatures_version_path =
      (materials_report.loaded_creatures || has_override_creatures_xml)
          ? std::filesystem::path()
          : version_data_path;
  if (!tryLoadCreatures(*client_data_service_, map_dir, client_path,
                        fallback_creatures_version_path) &&
      client_data_service_->getCreatures().empty()) {
    spdlog::warn("No creature data loaded. Spawns may look incorrect.");
  }

  const auto cwd_mounts = safeCurrentPath();
  for (const std::filesystem::path &cand : {
           map_dir.empty() ? std::filesystem::path() : (map_dir / "mounts.xml"),
           version_data_path.empty() ? std::filesystem::path() : (version_data_path / "mounts.xml"),
           data_root.empty() ? std::filesystem::path() : (data_root / "mounts.xml"),
           cwd_mounts.empty() ? std::filesystem::path() : (cwd_mounts / "data" / "mounts.xml")}) {
    if (isFilePresent(cand)) {
      client_data_service_->loadMountData(cand);
      break;
    }
  }
}

void MapLoadingService::syncBrushAndCreatureBindings() {
  if (!client_data_service_) {
    return;
  }

  for (const auto *brush : brush_registry_.getAllBrushes()) {
    const auto *wall_brush =
        MapEditor::Brushes::asBrush<MapEditor::Brushes::WallBrush>(brush);
    if (!wall_brush ||
        wall_brush->getType() != MapEditor::Brushes::BrushType::Wall) {
      continue;
    }

    wall_brush->forEachDoorTogglePair([&](uint16_t from_id, uint16_t to_id) {
      client_data_service_->registerDoorToggleMapping(from_id, to_id);
    });
  }

  const auto user_preview_toml =
      Services::StoragePaths::getPreviewItemsTomlPath();
  const auto bundled_preview_toml =
      Services::StoragePaths::findBundledPreviewItemsToml();
  bool loaded_base_toml = false;
  if (isFilePresent(bundled_preview_toml)) {
    loaded_base_toml =
        client_data_service_->loadPreviewItemsToml(bundled_preview_toml);
  }
  if (isFilePresent(user_preview_toml)) {
    (void)client_data_service_->loadPreviewItemsToml(
        user_preview_toml, /*layer_on_existing=*/loaded_base_toml);
  } else if (!loaded_base_toml) {
    client_data_service_->rebuildPreviewInteractions();
  }

  syncCreatureBrushesAndTilesets(*client_data_service_);
}

void MapLoadingService::syncCreatureBrushesAndTilesets(
    const Services::ClientDataService &client_data) {
  for (const auto &creature : client_data.getCreatures()) {
    if (!creature) {
      continue;
    }
    (void)brush_registry_.upsertCreatureBrush(creature->name,
                                              creature->outfit,
                                              creature->is_npc);
  }

  // Resolve any pending tileset placeholders now that custom creatures are registered.
  (void)tileset_service_.resolveAllPlaceholders();

  // Guarantee "Creature" -> "Imported" exists and sync any unassigned standard,
  // override, imported, or missing creatures into Creature palette tilesets.
  (void)tileset_service_.ensureCreatureTileset("Imported");
  (void)tileset_service_.syncUnassignedCreatureBrushes(
      client_data.getCreatures());
}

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
  const auto data_root = Services::StoragePaths::getBundledDataDir();

  std::filesystem::path final_metadata_path;
  if (!validateClientFiles(client_index, *version_info, effective_source,
                           data_root, final_metadata_path)) {
    return false;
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
    version_data_path =
        Services::StoragePaths::resolveVersionDataDir(version_info->getDataDirectory());
  }
  if (version_data_path.empty()) {
    version_data_path = version_info->resolveDataPath(data_root);
  }

  brush_registry_.setClientDataService(client_data_service_.get());
  tileset_service_.setClientDataService(client_data_service_.get());

  loadMaterialsAndOverrides(*version_info, map_dir, client_path,
                            version_data_path, data_root);
  syncBrushAndCreatureBindings();

  sprite_manager_ = std::make_unique<Services::SpriteManager>(
      client_data_service_->getSpriteSource(), version_info->isTransparent());

  sprite_manager_->initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  if (sprite_manager_->getAtlasManager().isInitialized()) {
    (void)sprite_manager_->getAtlasManager().getWhitePixel();
    (void)sprite_manager_->getInvalidItemPlaceholder();
    sprite_manager_->syncLUTWithAtlas();
  }

  spdlog::info("Client data loaded: {} items, {} sprites", result.item_count,
               result.sprite_count);
  return true;
}

Domain::Position MapLoadingService::findCameraCenter() const {
  if (!current_map_) {
    return Domain::Position(0, 0, 7);
  }

  // REDUX-WX MapInitialPositionResolver Tier 2 parity: prefer the first town
  // with a valid non-zero temple position before falling back to tile scans.
  for (const auto &town : current_map_->getTowns()) {
    if (town.temple_position.isValid() && town.temple_position.isPositive()) {
      spdlog::info("Initial camera center from town '{}' (id {}): ({},{},{})",
                   town.name, town.id, town.temple_position.x,
                   town.temple_position.y, town.temple_position.z);
      return town.temple_position;
    }
  }

  Domain::Position first_ground_floor_pos(0, 0, 7);
  bool found_ground_floor = false;
  Domain::Position first_any_floor_pos(0, 0, 7);
  bool found_any_floor = false;
  int min_x = INT_MAX, min_y = INT_MAX, max_x = 0, max_y = 0;
  int tiles_checked = 0;

  current_map_->forEachTileMutable([&](Domain::Tile *tile) {
    if (tile) {
      const auto pos = tile->getPosition();
      tiles_checked++;
      if (pos.x < min_x) min_x = pos.x;
      if (pos.y < min_y) min_y = pos.y;
      if (pos.x > max_x) max_x = pos.x;
      if (pos.y > max_y) max_y = pos.y;
      if (!found_any_floor) {
        first_any_floor_pos = pos;
        found_any_floor = true;
      }
      if (!found_ground_floor && pos.z == 7) {
        first_ground_floor_pos = pos;
        found_ground_floor = true;
      }
    }
  });

  spdlog::info("Map bounds: X=[{},{}], Y=[{},{}], checked {} tiles", min_x,
               max_x, min_y, max_y, tiles_checked);

  if (found_ground_floor) {
    return first_ground_floor_pos;
  }
  if (found_any_floor) {
    return first_any_floor_pos;
  }
  if (tiles_checked == 0) {
    return Domain::Position(0, 0, 7);
  }
  return Domain::Position((min_x + max_x) / 2, (min_y + max_y) / 2, 7);
}

} // namespace AppLogic
} // namespace MapEditor
