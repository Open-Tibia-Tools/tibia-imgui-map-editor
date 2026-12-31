#include "Application/ClientDataWorkerLoader.h"

#include "IO/CreatureXmlReader.h"
#include "IO/ItemXmlReader.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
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

} // namespace

bool ClientDataWorkerLoader::hasAuthoritativeItemsXml(
    const std::filesystem::path &map_dir,
    const std::filesystem::path &client_path,
    const std::filesystem::path &custom_items_xml_path) {
  if (!custom_items_xml_path.empty()) {
    return true;
  }
  for (const auto &base_dir : {map_dir, client_path}) {
    if (!base_dir.empty() &&
        !IO::ItemXmlReader::collectCandidatePaths(base_dir).empty()) {
      return true;
    }
  }
  return false;
}

bool ClientDataWorkerLoader::hasAuthoritativeCreatureXml(
    const std::filesystem::path & /*map_dir*/,
    const std::filesystem::path &client_path) {
  // Only client_path replaces bundled version_data_path; map_dir creature XMLs
  // always overlay on top (matching Tab 2+ MapSidecarLoader behavior).
  return !client_path.empty() &&
         !IO::CreatureXmlReader::collectCandidatePaths(client_path).empty();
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
    std::string proto_err;
    if (!IO::CatalogContentCodec::validateClientProtobufFiles(
            version_info, &proto_err, client_path)) {
      error_out = std::format(
          "Protobuf assets invalid for '{}' in '{}': {}", display_name,
          Utils::fromUtf8Path(client_path), proto_err);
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
  if (!custom_items_xml_path.empty()) {
    if (isRegularFile(custom_items_xml_path) &&
        client_data.loadItemData(custom_items_xml_path)) {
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

  struct ItemSourceDir {
    const std::filesystem::path &dir;
    const char *label;
  };
  const std::array<ItemSourceDir, 4> sources{{
      {map_dir, "map directory"},
      {client_path, "client directory"},
      {version_data_path, "version data folder"},
      {bundled_root, "bundled data folder"},
  }};

  for (const auto &src : sources) {
    if (src.dir.empty()) {
      continue;
    }
    const auto candidates = IO::ItemXmlReader::collectCandidatePaths(src.dir);
    if (candidates.empty()) {
      continue;
    }
    bool loaded_any_in_dir = false;
    for (const auto &file : candidates) {
      if (client_data.loadItemData(file)) {
        spdlog::info("Loaded {} from {}", Utils::fromUtf8Path(file.filename()),
                     src.label);
        loaded_any_in_dir = true;
      } else {
        spdlog::warn("Failed to load item XML '{}' from {}",
                     Utils::fromUtf8Path(file), src.label);
      }
    }
    if (loaded_any_in_dir) {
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
    const std::string key = Utils::pathComparisonKey(candidate);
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
    for (const auto &candidate :
         IO::CreatureXmlReader::collectCandidatePaths(base_dir)) {
      tryFile(candidate, source_label, standard);
    }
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
    const std::filesystem::path &client_path,
    const std::filesystem::path &version_data_path,
    const std::filesystem::path &data_root) {
  for (const std::filesystem::path &dir :
       {map_dir, client_path, version_data_path, data_root}) {
    if (dir.empty()) {
      continue;
    }
    const auto cand = Utils::findFileInDirIgnoreCase(dir, "mounts.xml");
    if (cand.empty()) {
      continue;
    }
    if (client_data.loadMountData(cand)) {
      break;
    }
    spdlog::warn("Failed to load mounts.xml from '{}'",
                 Utils::fromUtf8Path(cand));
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
  std::error_code map_ec;
  output.map_dir =
      request.pending_path.empty()
          ? std::filesystem::path()
          : (std::filesystem::is_directory(request.pending_path, map_ec) &&
                     !map_ec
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
  if (request.progress) {
    request.progress(85, "Loading item & creature definitions...");
  }

  output.loaded_items_xml = tryLoadItems(
      *client_data, output.map_dir, client_path, request.version_data_path,
      request.data_root, custom_items_xml_path);
  output.has_override_items_xml =
      !custom_items_xml_path.empty() || output.loaded_items_xml;
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  if (request.progress) {
    request.progress(92, "Loading creature definitions...");
  }

  // Only a successfully loaded client_path creature catalog suppresses bundled
  // version_data_path creatures; map_dir always overlays on top (Tab 1 == Tab 2+).
  const bool client_loaded_creatures =
      !client_path.empty() &&
      tryLoadCreatures(*client_data, {}, client_path, {});
  output.has_override_creatures_xml = client_loaded_creatures;
  bool base_loaded_creatures = client_loaded_creatures;
  if (!client_loaded_creatures && !request.version_data_path.empty()) {
    base_loaded_creatures =
        tryLoadCreatures(*client_data, {}, {}, request.version_data_path);
  }
  const bool map_loaded_creatures =
      !output.map_dir.empty() &&
      tryLoadCreatures(*client_data, output.map_dir, {}, {});
  output.loaded_creatures_xml = base_loaded_creatures || map_loaded_creatures;
  if (isCancelled()) {
    output.cancelled = true;
    output.error = "Client loading cancelled";
    return output;
  }

  loadMountDataIfPresent(*client_data, output.map_dir, client_path,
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
