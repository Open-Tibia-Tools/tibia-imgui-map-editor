#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientDataService.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor::AppLogic {

/**
 * Self-contained value snapshot for loading client assets on a worker thread.
 * Contains zero references to live registries, BrushRegistry, TilesetService,
 * or GPU state.
 */
struct ClientDataWorkerRequest {
  uint32_t client_index = 0;
  Domain::ClientVersion version_info;
  Domain::ItemDataSource effective_source = Domain::ItemDataSource::OTB;
  std::filesystem::path pending_path;
  std::filesystem::path data_root;
  std::filesystem::path version_data_path;
  bool ignore_signatures = false;
  Services::LoadProgressCallback progress;
  std::function<bool()> is_cancelled;
};

/**
 * Pure worker output transferred to the main thread for BrushRegistry,
 * TilesetService, and SpriteManager initialization.
 */
struct ClientDataWorkerOutput {
  bool success = false;
  bool cancelled = false;
  std::string error;
  std::unique_ptr<Services::ClientDataService> client_data;
  size_t item_count = 0;
  size_t sprite_count = 0;
  bool loaded_items_xml = false;
  bool loaded_creatures_xml = false;
  bool has_override_items_xml = false;
  bool has_override_creatures_xml = false;
  std::filesystem::path map_dir;
  std::filesystem::path client_path;
  std::filesystem::path version_data_path;
  std::filesystem::path data_root;
};

/**
 * Worker-safe client asset validator and loader (OTB/SRV/DAT/SPR/Protobuf +
 * items.xml, creatures.xml, mounts.xml). Performs zero GPU, ImGui,
 * BrushRegistry, or TilesetService mutations.
 */
class ClientDataWorkerLoader {
public:
  ClientDataWorkerLoader() = delete;

  [[nodiscard]] static bool validateClientFiles(
      uint32_t client_index, const Domain::ClientVersion &version_info,
      Domain::ItemDataSource effective_source,
      const std::filesystem::path &data_root,
      std::filesystem::path &final_metadata_path_out, std::string &error_out);

  [[nodiscard]] static ClientDataWorkerOutput
  load(const ClientDataWorkerRequest &request);

  [[nodiscard]] static bool hasAuthoritativeItemsXml(
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path,
      const std::filesystem::path &custom_items_xml_path);

  [[nodiscard]] static bool hasAuthoritativeCreatureXml(
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path);

  static bool tryLoadItems(
      Services::ClientDataService &client_data,
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path,
      const std::filesystem::path &version_data_path,
      const std::filesystem::path &bundled_root,
      const std::filesystem::path &custom_items_xml_path = {});

  static bool tryLoadCreatures(Services::ClientDataService &client_data,
                               const std::filesystem::path &map_dir,
                               const std::filesystem::path &client_path,
                               const std::filesystem::path &version_data_path);

  static void loadMountDataIfPresent(
      Services::ClientDataService &client_data,
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path,
      const std::filesystem::path &version_data_path,
      const std::filesystem::path &data_root);
};

} // namespace MapEditor::AppLogic
