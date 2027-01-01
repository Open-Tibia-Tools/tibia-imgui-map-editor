#pragma once

#include "Application/MapLoadingTypes.h"
#include <cstdint>
#include <memory>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ClientVersion;
}
namespace IO {
class ZoneCodecRegistry;
}
namespace Services {
class ClientDataService;
class ClientVersionRegistry;
class SpriteManager;
}

namespace AppLogic {

/**
 * Constructs and configures new empty maps with resolved format profile,
 * OTBM/item version headers, zone store, sprite lookup optimization, and
 * default camera center.
 */
class NewMapFactory {
public:
  NewMapFactory(Services::ClientVersionRegistry &version_registry,
                const IO::ZoneCodecRegistry *zone_codecs);

  NewMapFactory(const NewMapFactory &) = delete;
  NewMapFactory &operator=(const NewMapFactory &) = delete;

  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs) noexcept;

  [[nodiscard]] MapLoadingResult createForClientIndex(
      const Domain::NewMapConfig &config,
      uint32_t client_index,
      std::unique_ptr<Services::ClientDataService> client_data,
      std::unique_ptr<Services::SpriteManager> sprite_manager) const;

  [[nodiscard]] MapLoadingResult createWithExistingClientData(
      const Domain::NewMapConfig &config,
      const Services::ClientDataService *existing_client_data,
      Services::SpriteManager *existing_sprite_manager) const;

private:
  [[nodiscard]] std::unique_ptr<Domain::ChunkedMap> buildConfiguredMap(
      const Domain::NewMapConfig &config,
      uint32_t client_ver,
      const Domain::ClientVersion *client_version,
      const Services::ClientDataService *client_data) const;

  void applyFormatAndVersion(
      Domain::ChunkedMap &map,
      const Domain::NewMapConfig &config,
      const Domain::ClientVersion *client_version,
      const Services::ClientDataService *client_data) const;

  Services::ClientVersionRegistry &version_registry_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;
};

} // namespace AppLogic
} // namespace MapEditor
