#pragma once

#include "Domain/ClientVersionTypes.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <filesystem>
#include <optional>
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
  std::optional<Domain::ServerFamily> server_family_hint;
  bool allow_split_disk_probe = true;
};

struct FormatDetectionInput {
  std::filesystem::path otbm_path;
  OtbmResult header;
  std::optional<Domain::ItemDataSource> client_data_source;
  std::optional<Domain::FluidMapping> detected_fluid_mapping;
  std::string detected_xml_root;
};

struct FormatDetectionResult {
  Domain::ServerFamily server_family = Domain::ServerFamily::Tfs;
  Domain::FormatDetectionSource source =
      Domain::FormatDetectionSource::InferredFromClient;
  Domain::OtbmVersion otbm_version = Domain::OtbmVersion::V3;
  bool compress_gzip = false;
  Domain::SpawnStorageMode spawn_mode = Domain::SpawnStorageMode::Unified;
  std::string spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
  Domain::ZoneSystemId zone_system_id;
  std::string detected_zone_sidecar_rel;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  bool disk_probing_forbidden = false;
  std::vector<std::string> warnings;

  [[nodiscard]] Domain::MapFormatProfile toProfile() const;
};

class MapFormatDetector {
public:
  [[nodiscard]] static Domain::SpawnStorageMode
  detectSpawnMode(const SpawnProbeInput &input);

  [[nodiscard]] static Domain::ZoneSystemId
  detectZoneSystem(const ZoneCodecRegistry &registry,
                   const ZoneProbeContext &ctx,
                   std::vector<std::string> &warnings,
                   std::string *out_sidecar_rel = nullptr,
                   bool allow_disk_probe = true,
                   const Domain::EffectiveFormatRules *rules = nullptr);

  [[nodiscard]] static FormatDetectionResult
  detect(const FormatDetectionInput &input, const ZoneCodecRegistry &registry);

  [[nodiscard]] static Domain::MapFormatProfile
  probeFileHeaderAndSidecars(const std::filesystem::path &otbm_path,
                             const OtbmResult &header,
                             const ZoneCodecRegistry &registry,
                             std::vector<std::string> &warnings);

  [[nodiscard]] static bool
  isHeaderProtobufMap(const std::filesystem::path &otbm_path,
                      const OtbmResult &header);

private:
  MapFormatDetector() = delete;
};

} // namespace MapEditor::IO
