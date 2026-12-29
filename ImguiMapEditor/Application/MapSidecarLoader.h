#pragma once

#include "Domain/MapFormatProfile.h"
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
class ClientDataService;
}

namespace AppLogic {

class MapClientDataSynchronizer;

/**
 * Loads OTBM sidecar XML files (spawns/monsters/npcs, houses, zones, waypoints)
 * and synthesizes missing creature outfits/brushes referenced by sidecars.
 */
class MapSidecarLoader {
public:
  MapSidecarLoader(const MapClientDataSynchronizer &client_data_sync,
                   const IO::ZoneCodecRegistry *zone_codecs);

  MapSidecarLoader(const MapSidecarLoader &) = delete;
  MapSidecarLoader &operator=(const MapSidecarLoader &) = delete;

  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs) noexcept;

  void loadAll(const std::filesystem::path &otbm_path,
               Domain::ChunkedMap &map,
               Services::ClientDataService *client_data,
               std::vector<std::string> &warnings) const;

private:
  int loadSpawnSidecars(const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        Domain::SpawnStorageMode spawn_mode,
                        std::vector<std::string> &warnings) const;

  void loadHouseSidecar(const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        std::vector<std::string> &warnings) const;

  void loadZoneSidecars(const std::filesystem::path &dir,
                        const std::string &stem,
                        Domain::ChunkedMap &map,
                        const Domain::ZoneSystemId &zone_system_id,
                        std::vector<std::string> &warnings) const;

  void loadWaypoints(const std::filesystem::path &otbm_path,
                     Domain::ChunkedMap &map,
                     std::vector<std::string> &warnings) const;

  const MapClientDataSynchronizer &client_data_sync_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;
};

} // namespace AppLogic
} // namespace MapEditor
