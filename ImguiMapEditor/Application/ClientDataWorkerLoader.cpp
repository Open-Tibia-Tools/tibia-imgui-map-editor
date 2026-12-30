#include "Application/ClientDataWorkerLoader.h"

#include "IO/Protobuf/CatalogContentCodec.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace MapEditor::AppLogic {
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
                     bool allow_bundled_fallback,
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
  if (allow_bundled_fallback && !bundled_root.empty()) {
    search_locations.push_back(
        {bundled_root / filename, "Loaded bundled {}"});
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

} // namespace

bool ClientDataWorkerLoader::hasAuthoritativeItemsXml(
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

bool ClientDataWorkerLoader::hasAuthoritativeCreatureXml(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path) {
  for (const auto &base_dir : {map_dir, client_path}) {
    if (base_dir.empty()) {
      continue;
    }
    for (const auto &rel :
         {std::filesystem::path("creatures.xml"),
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

bool ClientDataWorkerLoader::validateClientFiles(
    uint32_t client_index, const Domain::ClientVersion &version_info,
    Domain::ItemDataSource effective_source,
    const std::filesystem::path &data_root,
    std::filesystem::path &final_metadata_path_out, std::string &error_out) {
  const auto client_path = version_info.getClientPath();
  const std::string display_name =
      version_info.getName().empty()
          ? std::format("Client #{}", client_index)
          : version_info.getName();
  spdlog::info("Checking client files (source mode: {}):",
               dataSourceLabel(effective_source));

  const auto custom_items_xml_path = version_info.getCustomItemsXmlPath();
  if (!custom_items_xml_path.empty() && !isRegularFile(custom_items_xml_path)) {
    error_out = std::format(
        "Configured custom items.xml '{}' does not exist for '{}' "
        "(refusing to fall back to bundled defaults).",
        Utils::fromUtf8Path(custom_items_xml_path), display_name);
    spdlog::error("{}", error_out);
    return false;
  }

  if (effective_source == Domain::ItemDataSource::Protobuf) {
    const auto catalog_path =
        IO::CatalogContentCodec::findCatalogPath(version_info, client_path);
    spdlog::info("  Catalog: {} -> {}", Utils::fromUtf8Path(catalog_path),
                 isFilePresent(catalog_path) ? "EXISTS" : "NOT FOUND");
    if (!isFilePresent(catalog_path)) {
      error_out = std::format(
          "Protobuf catalog-content.json was not found for '{}' in '{}'.",
          display_name, Utils::fromUtf8Path(client_path));
      spdlog::error("{}", error_out);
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
  const auto metadata_filename_path = Utils::toUtf8Path(metadata_filename);
  const auto metadata_fallback_path =
      data_root.empty() ? std::filesystem::path{}
                        : (data_root / metadata_filename_path);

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
  bool custom_db_missing = false;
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
        custom_db_missing = true;
        error_out = std::format(
            "Configured custom metadata file '{}' does not exist for '{}' "
            "(refusing to fall back to bundled defaults).",
            Utils::fromUtf8Path(metadata_path), display_name);
        spdlog::error("{}", error_out);
      }
      valid = false;
    }
  }

  if (!valid) {
    if (!custom_db_missing) {
      std::string missing_list;
      if (!isFilePresent(dat_path)) missing_list += " Tibia.dat";
      if (!isFilePresent(spr_path)) missing_list += " Tibia.spr";
      if (effective_source != Domain::ItemDataSource::DAT &&
          final_metadata_path_out.empty()) {
        missing_list += " " + metadata_filename;
      }
      error_out = std::format("Client files not found for '{}' in '{}'. Missing:{}",
                              display_name, Utils::fromUtf8Path(client_path),
                              missing_list);
      spdlog::error("{}", error_out);
    }
    return false;
  }
  return true;
}

bool ClientDataWorkerLoader::tryLoadItems(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &bundled_root,
    const std::filesystem::path &custom_items_xml_path) {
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
  if (tryLoadResource("items.xml", map_dir, client_path, bundled_root,
                      /*allow_bundled_fallback=*/false, load)) {
    return true;
  }
  if (tryLoadResource(std::filesystem::path("items") / "items.xml", map_dir,
                      client_path, bundled_root,
                      /*allow_bundled_fallback=*/false, load)) {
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
  if (!bundled_root.empty()) {
    if (const auto bundled_items = bundled_root / "items.xml";
        isRegularFile(bundled_items) && load(bundled_items)) {
      spdlog::info("Loaded bundled items.xml");
      return true;
    }
    if (const auto bundled_sub_items = bundled_root / "items" / "items.xml";
        isRegularFile(bundled_sub_items) && load(bundled_sub_items)) {
      spdlog::info("Loaded bundled items/items.xml");
      return true;
    }
  }
  return false;
}

bool ClientDataWorkerLoader::tryLoadCreatures(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path) {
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

void ClientDataWorkerLoader::loadMountDataIfPresent(
    Services::ClientDataService &client_data,
    const std::filesystem::path &map_dir,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &data_root) {
  for (const std::filesystem::path &cand : {
           map_dir.empty() ? std::filesystem::path() : (map_dir / "mounts.xml"),
           version_data_path.empty() ? std::filesystem::path()
                                     : (version_data_path / "mounts.xml"),
           data_root.empty() ? std::filesystem::path()
                             : (data_root / "mounts.xml")}) {
    if (isFilePresent(cand)) {
      client_data.loadMountData(cand);
      break;
    }
  }
}

ClientDataWorkerOutput
ClientDataWorkerLoader::load(const ClientDataWorkerRequest &request) {
  ClientDataWorkerOutput output;
  auto isCancelled = [&]() noexcept {
    return request.is_cancelled && request.is_cancelled();
  };
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  const auto &version_info = request.version_info;
  const auto client_path = version_info.getClientPath();
  output.client_path = client_path;
  output.version_data_path = request.version_data_path;
  output.data_root = request.data_root;
  output.map_dir =
      request.pending_path.empty()
          ? std::filesystem::path()
          : (request.effective_source == Domain::ItemDataSource::SRV
                 ? request.pending_path
                 : request.pending_path.parent_path());

  spdlog::info(
      "Client index {} (version {}) expected signatures: DAT=0x{:08X} "
      "SPR=0x{:08X} OTB={} (ignore_signatures={})",
      request.client_index, version_info.getVersion(),
      version_info.getDatSignature(), version_info.getSprSignature(),
      version_info.getOtbVersion(), request.ignore_signatures);

  std::filesystem::path final_metadata_path;
  if (!validateClientFiles(request.client_index, version_info,
                           request.effective_source, request.data_root,
                           final_metadata_path, output.error)) {
    return output;
  }
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  auto client_data = std::make_unique<Services::ClientDataService>();
  Services::LoadProgressCallback scaled_progress;
  if (request.progress) {
    scaled_progress = [&request](int pct, const std::string &status) {
      request.progress((std::clamp(pct, 0, 100) * 80) / 100, status);
    };
  }

  auto result = client_data->load(
      client_path, final_metadata_path, version_info, request.effective_source,
      scaled_progress, request.ignore_signatures, request.is_cancelled);

  if (result.cancelled || isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }
  if (!result.success) {
    output.error =
        result.error.empty() ? "Failed to load client data." : result.error;
    spdlog::error("Failed to load client data: {}", output.error);
    return output;
  }

  const auto custom_items_xml_path = version_info.getCustomItemsXmlPath();
  output.has_override_items_xml =
      hasAuthoritativeItemsXml(output.map_dir, client_path, custom_items_xml_path);
  output.has_override_creatures_xml =
      hasAuthoritativeCreatureXml(output.map_dir, client_path);

  if (request.progress) {
    request.progress(85, "Loading item & creature definitions...");
  }

  const std::filesystem::path fallback_items_version_path =
      output.has_override_items_xml ? std::filesystem::path()
                                    : request.version_data_path;
  output.loaded_items_xml = tryLoadItems(
      *client_data, output.map_dir, client_path, fallback_items_version_path,
      output.has_override_items_xml ? std::filesystem::path() : request.data_root,
      custom_items_xml_path);
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  if (request.progress) {
    request.progress(92, "Loading creature definitions...");
  }

  const std::filesystem::path fallback_creatures_version_path =
      output.has_override_creatures_xml ? std::filesystem::path()
                                        : request.version_data_path;
  output.loaded_creatures_xml = tryLoadCreatures(
      *client_data, output.map_dir, client_path, fallback_creatures_version_path);
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  loadMountDataIfPresent(*client_data, output.map_dir,
                         request.version_data_path, request.data_root);

  output.item_count = result.item_count;
  output.sprite_count = result.sprite_count;
  output.client_data = std::move(client_data);
  output.success = true;
  if (request.progress) {
    request.progress(100, "Client assets loaded");
  }
  return output;
}

} // namespace MapEditor::AppLogic
