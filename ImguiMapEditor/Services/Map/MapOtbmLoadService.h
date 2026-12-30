#pragma once

#include "Domain/Position.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/Map/MapSidecarLoader.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ChunkedMap;
class ClientVersion;
}
namespace IO {
class ZoneCodecRegistry;
}

namespace Services {

class ClientDataService;

struct OtbmMapLoadRequest {
  std::filesystem::path path;
  std::optional<IO::OtbmResult> preloaded_header;
  const ClientDataService *client_data = nullptr;
  const Domain::ClientVersion *client_version = nullptr;
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr;
  uint32_t map_client_version = 0;
  bool scan_map_local_creatures = false;
  bool detect_format_from_file_only = false;
  IO::OtbmProgressCallback progress;
  std::function<bool()> is_cancelled;
};

struct OtbmMapLoadResult {
  bool success = false;
  bool cancelled = false;
  std::string error;
  std::vector<std::string> warnings;
  IO::OtbmResult header;
  std::unique_ptr<Domain::ChunkedMap> map;
  SidecarLoadSummary sidecars;
  size_t tile_count = 0;
  size_t optional_borders_reconstructed = 0;
  Domain::Position camera_center{0, 0, 7};
};

/**
 * Shared, worker-safe OTBM + sidecar loading service (ImGui-free).
 *
 * Runs header probe -> MapFormatDetector -> EffectiveFormatRules ->
 * OtbmReader::read -> post-read format profile -> MapSidecarLoader::loadAll ->
 * optional border flag reconstruction. Never mutates `ClientDataService`.
 */
class MapOtbmLoadService {
public:
  MapOtbmLoadService() = delete;

  [[nodiscard]] static OtbmMapLoadResult
  load(const OtbmMapLoadRequest &request);

  [[nodiscard]] static size_t reconstructOptionalBorderFlags(
      Domain::ChunkedMap &map,
      const ::MapEditor::Brushes::BrushRegistry &registry);

  [[nodiscard]] static Domain::Position
  findCameraCenter(const Domain::ChunkedMap &map);
};

} // namespace Services
} // namespace MapEditor
