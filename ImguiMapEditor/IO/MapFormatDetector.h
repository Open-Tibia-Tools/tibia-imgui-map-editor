#pragma once

#include "Domain/MapFormatProfile.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor::IO {

struct SpawnProbeInput {
  std::filesystem::path otbm_path;
  std::string stem;
  uint32_t otbm_version = 0;
  std::string header_spawn_file;
  std::string header_monster_file;
  std::string header_npc_file;
  bool has_ext_spawn_npc_file = false;
  std::string detected_xml_root; // Optional pre-parsed root tag ("spawns"/"monsters"/"npcs")
};

class MapFormatDetector {
public:
  [[nodiscard]] static Domain::SpawnStorageMode
  detectSpawnMode(const SpawnProbeInput &input);

  [[nodiscard]] static Domain::ZoneSystemId
  detectZoneSystem(const ZoneCodecRegistry &registry,
                   const ZoneProbeContext &ctx,
                   std::vector<std::string> &warnings,
                   std::string *out_sidecar_rel = nullptr);

  [[nodiscard]] static Domain::MapFormatProfile
  probeFileHeaderAndSidecars(const std::filesystem::path &otbm_path,
                             const OtbmResult &header,
                             const ZoneCodecRegistry &registry,
                             std::vector<std::string> &warnings);

private:
  MapFormatDetector() = delete;
};

} // namespace MapEditor::IO
