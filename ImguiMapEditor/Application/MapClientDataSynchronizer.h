#pragma once

#include "Application/ClientDataWorkerLoader.h"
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
  bool cancelled = false;
  std::string error;
  std::unique_ptr<Services::ClientDataService> client_data;
  std::unique_ptr<Services::SpriteManager> sprite_manager;
};

/**
 * Coordinates worker-safe client asset loading (via ClientDataWorkerLoader)
 * with main-thread materials/tilesets/palettes loading and BrushRegistry /
 * TilesetService / SpriteManager synchronization.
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
      const std::filesystem::path &path, const IO::OtbmResult &header,
      uint32_t &current_client_index, std::string &error_out) const;

  [[nodiscard]] std::optional<ClientDataWorkerRequest> buildWorkerRequest(
      uint32_t client_index, const std::filesystem::path &pending_path,
      std::optional<Domain::ItemDataSource> source_override,
      bool ignore_signatures, std::string &error_out) const;

  [[nodiscard]] ClientDataLoadOutput commitWorkerOutput(
      ClientDataWorkerOutput worker_output,
      const Domain::ClientVersion &version_info) const;

  void unbindClientData() const;

  void syncCreatureBrushesAndTilesets(
      const Services::ClientDataService &client_data) const;

private:
  void loadMaterialsAndOverrides(
      Services::ClientDataService &client_data,
      const Domain::ClientVersion &version_info,
      const ClientDataWorkerOutput &worker_output) const;

  void syncBrushAndCreatureBindings(
      Services::ClientDataService &client_data) const;

  Services::ClientVersionRegistry &version_registry_;
  Brushes::BrushRegistry &brush_registry_;
  Services::TilesetService &tileset_service_;
};

} // namespace AppLogic
} // namespace MapEditor
