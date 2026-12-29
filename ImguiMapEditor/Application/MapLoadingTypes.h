#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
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
 * Configuration for creating a new map.
 */
struct NewMapConfig {
  std::string map_name;
  uint16_t map_width = Config::Map::DEFAULT_MAP_SIZE;
  uint16_t map_height = Config::Map::DEFAULT_MAP_SIZE;
  uint32_t otbm_version = Domain::toRawOtbmVersion(Domain::OtbmVersion::V3);
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  uint32_t client_index = 0;
  std::string description;
  std::optional<Domain::MapFormatProfile> format_profile;
};

/**
 * Result of a map loading operation with full resource ownership.
 * Transfers ownership immediately - no follow-up takeX() calls needed.
 */
struct MapLoadingResult {
  bool success = false;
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
