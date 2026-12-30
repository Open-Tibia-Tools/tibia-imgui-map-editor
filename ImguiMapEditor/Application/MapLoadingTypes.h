#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/NewMapConfig.h"
#include "Domain/Position.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace AppLogic {

/**
 * Result of a map loading operation with full resource ownership.
 * Transfers ownership immediately - no follow-up takeX() calls needed.
 */
struct MapLoadingResult {
  bool success = false;
  bool rejected_by_validator = false;
  std::string error;
  std::vector<std::string> warnings;
  Domain::Position camera_center{0, 0, 7};

  // Resources - ownership transferred to caller
  // NOTE: MapRenderer is NOT included here - use
  // RenderingManager::createRenderer()
  std::unique_ptr<Domain::ChunkedMap> map;
  std::unique_ptr<Services::ClientDataService> client_data;
  std::unique_ptr<Services::SpriteManager> sprite_manager;
};

} // namespace AppLogic
} // namespace MapEditor
