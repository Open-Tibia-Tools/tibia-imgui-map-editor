#include "MapDefaultsResolver.h"
#include "Application/ClientVersionManager.h"
#include "Domain/ClientVersion.h"

namespace MapEditor::AppLogic {

Domain::MapFormatProfile MapDefaultsResolver::defaultProfileForClient(
    const Domain::ClientVersion *client) {
  Domain::MapFormatProfile profile;
  if (client && client->getDataSource() == Domain::ItemDataSource::Protobuf) {
    profile.otbm_version = 4u; // OTBM V5
    profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    profile.zone_system_id = std::string(Domain::ZoneSystems::kCanary);
    return profile;
  }
  profile.otbm_version = 2u; // OTBM V3 default for OTB/SRV clients
  profile.spawn_mode = Domain::SpawnStorageMode::Unified;
  profile.zone_system_id.clear();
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
