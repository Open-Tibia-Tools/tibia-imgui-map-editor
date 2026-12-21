#pragma once

#include "Domain/MapFormatProfile.h"

namespace MapEditor {
class ClientVersionManager;
namespace Domain {
class ClientVersion;
}

namespace AppLogic {

struct ResolvedNewMapDefaults {
  Domain::MapFormatProfile profile;
  bool locked_by_workspace = false;
};

class MapDefaultsResolver {
public:
  [[nodiscard]] static ResolvedNewMapDefaults
  resolveNewMapDefaults(const ClientVersionManager *version_manager,
                        const Domain::ClientVersion *selected_client);

  [[nodiscard]] static Domain::MapFormatProfile
  defaultProfileForClient(const Domain::ClientVersion *client);

private:
  MapDefaultsResolver() = delete;
};

} // namespace AppLogic
} // namespace MapEditor
