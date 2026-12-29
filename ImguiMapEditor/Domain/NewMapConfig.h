#pragma once

#include "Core/Config.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <optional>
#include <string>

namespace MapEditor::Domain {

/**
 * Configuration for creating a new map.
 */
struct NewMapConfig {
  std::string map_name;
  uint16_t map_width = Config::Map::DEFAULT_MAP_SIZE;
  uint16_t map_height = Config::Map::DEFAULT_MAP_SIZE;
  uint32_t otbm_version = toRawOtbmVersion(OtbmVersion::V3);
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  uint32_t client_index = 0;
  std::string description;
  std::optional<MapFormatProfile> format_profile;
};

} // namespace MapEditor::Domain
