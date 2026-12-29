#pragma once

#include "Domain/ClientVersionTypes.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ClientVersion;
}
namespace IO {
struct OtbmResult;
}
namespace Services {
class ClientVersionRegistry;
class TilesetService;
}

namespace AppLogic {

/**
 * Owned client-data and sprite-manager pair produced by
 * MapClientDataSynchronizer. Declared with client_data before sprite_manager
 * so SpriteManager is destroyed before the ClientDataService whose
 * SpriteSource it references.
 */
struct ClientDataLoadOutput {
  bool success = false;
  std::unique_ptr<Services::ClientDataService> client_data;
  std::unique_ptr<Services::SpriteManager> sprite_manager;
};

/**
 * Validates and loads client assets (OTB/SRV/DAT/SPR/Protobuf), applies
 * materials/tilesets/palettes and XML item/creature/mount overrides, and
 * synchronizes BrushRegistry and TilesetService bindings.
 */
class MapClientDataSynchronizer {
public:
  MapClientDataSynchronizer(Services::ClientVersionRegistry &version_registry,
                            Brushes::BrushRegistry &brush_registry,
                            Services::TilesetService &tileset_service);

  MapClientDataSynchronizer(const MapClientDataSynchronizer &) = delete;
  MapClientDataSynchronizer &
  operator=(const MapClientDataSynchronizer &) = delete;

  [[nodiscard]] bool resolveClientIndexForOtbm(
      const std::filesystem::path &path,
      const IO::OtbmResult &header,
      uint32_t &current_client_index,
      std::string &error_out) const;

  [[nodiscard]] ClientDataLoadOutput load(
      uint32_t client_index,
      const std::filesystem::path &pending_path,
      std::optional<Domain::ItemDataSource> source_override = std::nullopt,
      bool ignore_signatures = false) const;

  void unbindClientData() const;

  bool loadMapLocalCreatures(Services::ClientDataService &client_data,
                             const std::filesystem::path &map_dir) const;

  void syncCreatureBrushesAndTilesets(
      const Services::ClientDataService &client_data) const;

  static void optimizeItemSprites(Services::ClientDataService *client_data,
                                  Services::SpriteManager *sprite_manager,
                                  bool log_result = true);

private:
  [[nodiscard]] bool validateClientFiles(
      uint32_t client_index,
      const Domain::ClientVersion &version_info,
      Domain::ItemDataSource effective_source,
      const std::filesystem::path &data_root,
      std::filesystem::path &final_metadata_path_out) const;

  void loadMaterialsAndOverrides(
      Services::ClientDataService &client_data,
      const Domain::ClientVersion &version_info,
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path,
      const std::filesystem::path &version_data_path,
      const std::filesystem::path &data_root) const;

  void syncBrushAndCreatureBindings(
      Services::ClientDataService &client_data) const;

  bool tryLoadCreatures(Services::ClientDataService &client_data,
                        const std::filesystem::path &map_dir,
                        const std::filesystem::path &client_path,
                        const std::filesystem::path &version_data_path) const;

  bool tryLoadItems(
      Services::ClientDataService &client_data,
      const std::filesystem::path &map_dir,
      const std::filesystem::path &client_path,
      const std::filesystem::path &version_data_path,
      const std::filesystem::path &custom_items_xml_path = {}) const;

  Services::ClientVersionRegistry &version_registry_;
  Brushes::BrushRegistry &brush_registry_;
  Services::TilesetService &tileset_service_;
};

} // namespace AppLogic
} // namespace MapEditor
