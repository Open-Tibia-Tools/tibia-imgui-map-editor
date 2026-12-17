#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace MapEditor {
namespace Services {

struct DetailedAssetDetection {
  Domain::ClientAssetDetectionResult base;
  std::optional<Domain::ItemDataSource> detected_source;
  size_t sprite_sheet_count = 0;
  size_t object_count = 0;
  size_t outfit_count = 0;
  size_t effect_count = 0;
  size_t missile_count = 0;
  std::filesystem::path catalog_path;
  std::filesystem::path appearances_path;
};

class ClientAssetDetector {
public:
  static DetailedAssetDetection
  detectDetailed(const std::filesystem::path &client_path,
                 const std::string &metadata_file = {},
                 const std::string &sprites_file = {},
                 const std::map<uint32_t, Domain::ClientVersion> *versions = nullptr);

  static Domain::ClientAssetDetectionResult
  detect(const std::filesystem::path &client_path,
         const std::string &metadata_file,
         const std::string &sprites_file,
         const std::map<uint32_t, Domain::ClientVersion> *versions = nullptr);

  static uint32_t
  detectVersion(const std::filesystem::path &folder,
                const std::map<uint32_t, Domain::ClientVersion> &versions);
};

} // namespace Services
} // namespace MapEditor
