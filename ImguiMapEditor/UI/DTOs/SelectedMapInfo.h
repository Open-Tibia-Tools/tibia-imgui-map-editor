#pragma once

#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <optional>
#include <string>

namespace MapEditor {
namespace UI {

/**
 * Selected map metadata display
 */
struct SelectedMapInfo {
  std::string name;
  std::string description;          // Map description from OTBM
  uint32_t width = 0;               // Map width in tiles
  uint32_t height = 0;              // Map height in tiles
  uint32_t client_version = 0;      // Client version (e.g., 860 = 8.60)
  uint32_t otbm_version = 0;        // OTBM format version (0-4 = v1..v5)
  uint32_t items_major_version = 0; // OTB items major version
  uint32_t items_minor_version = 0; // OTB items minor version (raw from file)
  std::string house_file;           // House XML filename
  std::string spawn_file;           // Spawn XML filename
  std::string monster_file;         // Split monster spawn XML filename
  std::string npc_file;             // Split NPC spawn XML filename
  std::string zone_file;            // Canary zones XML filename
  std::string created;              // Creation/last modified date
  bool is_compressed = false;       // GZIP compressed OTBM
  bool is_sec = false;              // True when directory is a .sec map
  bool valid = false;

  // Detected spawn layout (controls Monster/NPC vs Spawn File rows in Map Details)
  std::optional<Domain::SpawnStorageMode> spawn_mode;

  [[nodiscard]] uint32_t displayOtbmVersion() const noexcept {
    return otbm_version <= Domain::kOtbmVersionMax
               ? Domain::toDisplayOtbmVersion(
                     Domain::otbmVersionFromRaw(otbm_version))
               : otbm_version;
  }
};

} // namespace UI
} // namespace MapEditor
