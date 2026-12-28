#include "MapDefaultsResolver.h"
#include "Application/ClientVersionManager.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"

namespace MapEditor::AppLogic {

Domain::MapFormatProfile MapDefaultsResolver::defaultProfileForClient(
    const Domain::ClientVersion *client) {
  if (client) {
    return Domain::resolveDefaultMapFormatProfile(*client);
  }
  Domain::MapFormatProfile profile;
  profile.server_family = Domain::ServerFamily::Tfs;
  profile.otbm_version = Domain::OtbmVersion::V3;
  profile.spawn_mode = Domain::SpawnStorageMode::Unified;
  profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
  profile.zone_system_id.clear();
  profile.fluid_mapping = Domain::FluidMapping::Tfs;
  return profile;
}

ResolvedNewMapDefaults MapDefaultsResolver::resolveNewMapDefaults(
    const ClientVersionManager *version_manager,
    const Domain::ClientVersion *selected_client) {
  if (version_manager && version_manager->hasWorkspaceMappingIntent()) {
    return ResolvedNewMapDefaults{
        *version_manager->getWorkspaceMappingIntent(), true};
  }
  return ResolvedNewMapDefaults{defaultProfileForClient(selected_client),
                                false};
}

} // namespace MapEditor::AppLogic
