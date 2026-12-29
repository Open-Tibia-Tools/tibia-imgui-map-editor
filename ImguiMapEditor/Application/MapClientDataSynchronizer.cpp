#include "MapClientDataSynchronizer.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace AppLogic {

namespace {

bool isFilePresent(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::exists(p, ec) && !ec &&
         !std::filesystem::is_directory(p, ec) && !ec;
}

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
}

std::filesystem::path safeCurrentPath() {
  std::error_code ec;
  const auto cwd = std::filesystem::current_path(ec);
  return ec ? std::filesystem::path() : cwd;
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

template <typename LoaderFunc>
bool tryLoadResource(const std::filesystem::path &filename,
                     const std::filesystem::path &map_dir,
                     const std::filesystem::path &client_path,
                     const std::filesystem::path &bundled_root,
                     LoaderFunc loader) {
  struct SearchLocation {
    std::filesystem::path path;
    std::string_view message_format;
  };

  std::vector<SearchLocation> search_locations;
  if (!map_dir.empty()) {
    search_locations.push_back(
        {map_dir / filename, "Loaded {} from map directory"});
  }
  if (!client_path.empty()) {
    search_locations.push_back(
        {client_path / filename, "Loaded {} from client directory"});
  }
  if (!bundled_root.empty()) {
    search_locations.push_back(
        {bundled_root / filename, "Loaded bundled {}"});
  } else {
    search_locations.push_back(
        {std::filesystem::path("data") / filename, "Loaded bundled {}"});
  }

  for (const auto &loc : search_locations) {
    std::error_code ec;
    if (std::filesystem::exists(loc.path, ec) && !ec && loader(loc.path)) {
      spdlog::info(fmt::runtime(loc.message_format),
                   Utils::fromUtf8Path(filename));
      return true;
    }
  }

  return false;
}

void loadMountDataIfPresent(Services::ClientDataService &client_data,
                            const std::filesystem::path &map_dir,
                            const std::filesystem::path &version_data_path,
                            const std::filesystem::path &data_root) {
  const auto cwd_mounts = safeCurrentPath();
  for (const std::filesystem::path &cand : {
           map_dir.empty() ? std::filesystem::path() : (map_dir / "mounts.xml"),
           version_data_path.empty() ? std::filesystem::path()
                                     : (version_data_path / "mounts.xml"),
           data_root.empty() ? std::filesystem::path()
                             : (data_root / "mounts.xml"),
           cwd_mounts.empty() ? std::filesystem::path()
                              : (cwd_mounts / "data" / "mounts.xml")}) {
    if (isFilePresent(cand)) {
      client_data.loadMountData(cand);
      break;
    }
  }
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

void MapClientDataSynchronizer::optimizeItemSprites(
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    bool log_result) {
  if (!client_data || !sprite_manager) {
    return;
  }
  const size_t cached =
      sprite_manager->optimizeItemSprites(client_data->getItemTypes(), true);
  if (log_result) {
    spdlog::info("Sprite caching: {} item types now use direct lookup", cached);
  }
}

bool MapClientDataSynchronizer::validateClientFiles(
    uint32_t client_index,
    const Domain::ClientVersion &version_info,
    Domain::ItemDataSource effective_source,
    const std::filesystem::path &data_root,
    std::filesystem::path &final_metadata_path_out) const {
  const auto client_path = version_info.getClientPath();
  spdlog::info("Checking client files (source mode: {}):",
               dataSourceLabel(effective_source));

  if (effective_source == Domain::ItemDataSource::Protobuf) {
    const auto catalog_path =
        IO::CatalogContentCodec::findCatalogPath(version_info, client_path);
    spdlog::info("  Catalog: {} -> {}", Utils::fromUtf8Path(catalog_path),
                 isFilePresent(catalog_path) ? "EXISTS" : "NOT FOUND");
    if (!isFilePresent(catalog_path)) {
      spdlog::error(
          "Protobuf catalog-content.json not found for index {} in '{}'",
          client_index, Utils::fromUtf8Path(client_path));
      return false;
    }
    return true;
  }

  const auto metadata_path =
      version_info.getItemMetadataPath(effective_source, data_root);
  const std::string default_meta_name =
      (effective_source == Domain::ItemDataSource::SRV) ? "items.srv"
                                                        : "items.otb";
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
    spdlog::error(
        "Client files not found for index {} in path '{}'. Missing:{}",
        client_index, Utils::fromUtf8Path(client_path), missing_list);
    return false;
  }
  return true;
}

void MapClientDataSynchronizer::loadMaterialsAndOverrides(
    Services::ClientDataService &client_data,
    const Domain::ClientVersion &version_info,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &data_root) const {
  Brushes::Xml::MaterialsLoadReport materials_report;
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
    custom_items_loaded = tryLoadItems(client_data, map_dir, client_path,
                                       fallback_items_version_path,
                                       custom_items_xml_path);
  };

  if (version_data_path.empty()) {
    spdlog::warn(
        "Data directory '{}' not found. Skipping materials/tilesets/palettes loading.",
        version_info.getDataDirectory());
  } else {
    spdlog::info("Loading materials from: {}",
                 Utils::fromUtf8Path(version_data_path));
    const Services::MaterialsLoadOptions materials_options{
        .skip_bundled_items = has_override_items_xml,
        .skip_bundled_creatures = has_override_creatures_xml,
    };
    materials_report = tileset_service_.loadMaterials(
        version_data_path,
        [&](const Brushes::Xml::MaterialsLoadReport &partial_report) {
          applyItemsBeforeTilesets(partial_report.loaded_items);
        },
        materials_options);
    if (!materials_report.ok) {
      spdlog::warn(
          "materials.xml not found in '{}'. Falling back to direct loading.",
          Utils::fromUtf8Path(version_data_path));
    }
    if (!materials_report.ok || !materials_report.loaded_tilesets) {
      applyItemsBeforeTilesets(materials_report.ok &&
                               materials_report.loaded_items);
      if (!tileset_service_.loadTilesets(version_data_path)) {
        spdlog::warn("No tilesets found in '{}'.",
                     Utils::fromUtf8Path(version_data_path));
      }
    }
    if (!materials_report.ok || !materials_report.loaded_palettes) {
      if (!tileset_service_.loadPalettes(version_data_path)) {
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
  if (!tryLoadCreatures(client_data, map_dir, client_path,
                        fallback_creatures_version_path) &&
      client_data.getCreatures().empty()) {
    spdlog::warn("No creature data loaded. Spawns may look incorrect.");
  }

  loadMountDataIfPresent(client_data, map_dir, version_data_path, data_root);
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
  if (isFilePresent(bundled_preview_toml)) {
    loaded_base_toml = client_data.loadPreviewItemsToml(bundled_preview_toml);
  }
  if (isFilePresent(user_preview_toml)) {
    (void)client_data.loadPreviewItemsToml(
        user_preview_toml, /*layer_on_existing=*/loaded_base_toml);
  } else if (!loaded_base_toml) {
    client_data.rebuildPreviewInteractions();
  }

  syncCreatureBrushesAndTilesets(client_data);
}

void MapClientDataSynchronizer::syncCreatureBrushesAndTilesets(
    const Services::ClientDataService &client_data) const {
  for (const auto &creature : client_data.getCreatures()) {
    if (!creature) {
      continue;
    }
    (void)brush_registry_.upsertCreatureBrush(creature->name,
                                              creature->outfit,
                                              creature->is_npc);
  }

  // Resolve any pending tileset placeholders now that custom creatures are
  // registered.
  (void)tileset_service_.resolveAllPlaceholders();

  // Guarantee "Creature" -> "Imported" exists and sync any unassigned standard,
  // override, imported, or missing creatures into Creature palette tilesets.
  (void)tileset_service_.ensureCreatureTileset("Imported");
  (void)tileset_service_.syncUnassignedCreatureBrushes(
      client_data.getCreatures());
}

bool MapClientDataSynchronizer::loadMapLocalCreatures(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir) const {
  return tryLoadCreatures(client_data, map_dir, {}, {});
}

bool MapClientDataSynchronizer::tryLoadCreatures(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path) const {
  std::unordered_set<std::string> loaded_paths;
  bool loaded_any = false;

  auto tryFile = [&](const std::filesystem::path &candidate,
                     const char *source_label, bool standard) {
    if (!isRegularFile(candidate)) {
      return;
    }
    const std::string key = Utils::toLowerAscii(
        Utils::toGenericUtf8Path(Utils::safeAbsolutePath(candidate)));
    if (!loaded_paths.insert(key).second) {
      return;
    }
    if (client_data.loadCreatureData(candidate, nullptr, standard)) {
      spdlog::info("Loaded {} from {}",
                   Utils::fromUtf8Path(candidate.filename()), source_label);
      loaded_any = true;
    }
  };

  auto scanDir = [&](const std::filesystem::path &base_dir,
                     const char *source_label, bool standard) {
    if (base_dir.empty()) {
      return;
    }
    // Load all present creature/monster/NPC definition XMLs without
    // short-circuiting so monster-only creatures.xml never blocks
    // creatures/npcs.xml or root npcs.xml.
    tryFile(base_dir / "creatures.xml", source_label, standard);
    tryFile(base_dir / "creatures" / "creatures.xml", source_label, standard);
    tryFile(base_dir / "monsters.xml", source_label, standard);
    tryFile(base_dir / "npcs.xml", source_label, standard);
    tryFile(base_dir / "creatures" / "monsters.xml", source_label, standard);
    tryFile(base_dir / "creatures" / "npcs.xml", source_label, standard);
  };

  // Precedence: bundled version data < client directory < map directory
  scanDir(version_data_path, "version data folder", true);
  scanDir(client_path, "client directory", false);
  scanDir(map_dir, "map directory", false);
  return loaded_any;
}

bool MapClientDataSynchronizer::tryLoadItems(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &custom_items_xml_path) const {
  const auto load = [&client_data](const std::filesystem::path &path) {
    return client_data.loadItemData(path);
  };

  if (!custom_items_xml_path.empty()) {
    if (isRegularFile(custom_items_xml_path) && load(custom_items_xml_path)) {
      spdlog::info("Loaded custom items.xml from: {}",
                   Utils::fromUtf8Path(custom_items_xml_path));
      return true;
    }
    spdlog::error(
        "Configured custom items.xml '{}' could not be loaded "
        "(refusing to fall back to bundled defaults).",
        Utils::fromUtf8Path(custom_items_xml_path));
    return false;
  }
  const auto bundled_root = version_registry_.getStoragePaths().getBundledDataDir();
  if (tryLoadResource("items.xml", map_dir, client_path, bundled_root, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("items") / "items.xml", map_dir,
                      client_path, bundled_root, load)) {
    return true;
  }
  if (!version_data_path.empty()) {
    const auto version_items_file = version_data_path / "items" / "items.xml";
    if (isRegularFile(version_items_file) && load(version_items_file)) {
      spdlog::info("Loaded items.xml from version data folder");
      return true;
    }
    const auto version_root_file = version_data_path / "items.xml";
    if (isRegularFile(version_root_file) && load(version_root_file)) {
      spdlog::info("Loaded items.xml from version data root");
      return true;
    }
  }
  return false;
}

bool MapClientDataSynchronizer::resolveClientIndexForOtbm(
    const std::filesystem::path &path,
    const IO::OtbmResult &header,
    uint32_t &current_client_index,
    std::string &error_out) const {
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
          cv->validateFiles(data_root)) {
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

ClientDataLoadOutput MapClientDataSynchronizer::load(
    uint32_t client_index,
    const std::filesystem::path &pending_path,
    std::optional<Domain::ItemDataSource> source_override,
    bool ignore_signatures) const {
  ClientDataLoadOutput output;
  auto *version_info = version_registry_.getVersion(client_index);
  if (!version_info) {
    spdlog::error("Unknown client index: {}", client_index);
    return output;
  }

  spdlog::info(
      "Client index {} (version {}) expected signatures: DAT=0x{:08X} "
      "SPR=0x{:08X} OTB={} (ignore_signatures={})",
      client_index, version_info->getVersion(),
      version_info->getDatSignature(), version_info->getSprSignature(),
      version_info->getOtbVersion(), ignore_signatures);

  const auto client_path = version_info->getClientPath();
  const auto effective_source =
      source_override.value_or(version_info->getDataSource());
  const auto data_root = version_registry_.getStoragePaths().getBundledDataDir();

  std::filesystem::path final_metadata_path;
  if (!validateClientFiles(client_index, *version_info, effective_source,
                           data_root, final_metadata_path)) {
    return output;
  }

  auto client_data = std::make_unique<Services::ClientDataService>();
  auto result = client_data->load(
      client_path, final_metadata_path, *version_info, effective_source,
      [](int percent, const std::string &status) {
        spdlog::info("Loading: {}% - {}", percent, status);
      },
      ignore_signatures);

  if (!result.success) {
    spdlog::error("Failed to load client data: {}", result.error);
    return output;
  }

  const auto map_dir = pending_path.empty()
                           ? std::filesystem::path()
                           : (effective_source == Domain::ItemDataSource::SRV)
                                 ? pending_path
                                 : pending_path.parent_path();

  const auto &storage_paths = version_registry_.getStoragePaths();
  std::filesystem::path version_data_path;
  if (!version_info->getDataDirectory().empty()) {
    version_data_path = storage_paths.resolveVersionDataDir(
        version_info->getDataDirectory());
  }
  if (version_data_path.empty()) {
    version_data_path = version_info->resolveDataPath(data_root);
  }

  brush_registry_.setClientDataService(client_data.get());
  tileset_service_.setClientDataService(client_data.get());

  loadMaterialsAndOverrides(*client_data, *version_info, map_dir, client_path,
                            version_data_path, data_root);
  syncBrushAndCreatureBindings(*client_data);

  auto sprite_manager = std::make_unique<Services::SpriteManager>(
      client_data->getSpriteSource(), version_info->isTransparent());

  sprite_manager->initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  if (sprite_manager->getAtlasManager().isInitialized()) {
    (void)sprite_manager->getAtlasManager().getWhitePixel();
    (void)sprite_manager->getInvalidItemPlaceholder();
    sprite_manager->syncLUTWithAtlas();
  }

  spdlog::info("Client data loaded: {} items, {} sprites", result.item_count,
               result.sprite_count);

  output.client_data = std::move(client_data);
  output.sprite_manager = std::move(sprite_manager);
  output.success = true;
  return output;
}

} // namespace AppLogic
} // namespace MapEditor
