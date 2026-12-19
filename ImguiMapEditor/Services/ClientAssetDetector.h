#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Services {

/// Little-endian magic for encrypted Tibia 11 ('ENC3') .dat/.spr containers.
inline constexpr uint32_t kEnc3Magic = 0x33434E45u;

/// Where a detected companion asset (items.otb / items.srv / items.xml) came from.
enum class AssetSourceOrigin : uint8_t {
  None,
  ClientFolder,
  BundledData,
  UserOverride
};

/// Thread-safe, immutable value snapshot of a known client profile or template
/// used as a signature/version/flag hint during folder detection.
struct ClientVersionHint {
  uint32_t version = 0;
  std::string name;
  Domain::ItemDataSource source = Domain::ItemDataSource::OTB;
  uint32_t dat_signature = 0;
  uint32_t spr_signature = 0;
  uint32_t otb_id = 0;
  uint32_t otb_major = 0;
  bool extended = false;
  bool transparency = false;
  bool frame_durations = false;
  bool frame_groups = false;
  std::string data_directory;
  bool is_template = false;
  Domain::DatFormat dat_format = Domain::DatFormat::Unknown;
};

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

  std::optional<std::string> matched_template_name;
  std::optional<uint32_t> matched_version;
  std::optional<std::string> matched_data_directory;
  std::optional<Domain::ItemDataSource> matched_source;
  std::optional<uint32_t> matched_otb_id;
  std::optional<uint32_t> matched_otb_major;

  std::optional<std::string> items_db_path;
  AssetSourceOrigin items_db_origin = AssetSourceOrigin::None;
  std::optional<std::string> items_xml_path;
  AssetSourceOrigin items_xml_origin = AssetSourceOrigin::None;

  std::optional<std::string> otfi_file_name;
  bool is_encrypted_enc3 = false;
  std::string fatal_error;
  uint32_t sprite_count = 0;
};

class ClientAssetDetector {
public:
  /**
   * Build a thread-safe snapshot of hints combining BOTH saved client profiles
   * and built-in templates (preventing 0-hint detection on fresh installs).
   */
  [[nodiscard]] static std::vector<ClientVersionHint>
  buildHintSnapshot(const std::map<uint32_t, Domain::ClientVersion> &versions,
                    const std::vector<Domain::ClientTemplate> &templates);

  /**
   * Deep folder detection using an immutable hint snapshot and optional bundled data root.
   */
  [[nodiscard]] static DetailedAssetDetection
  detectDetailed(const std::filesystem::path &client_path,
                 const std::string &metadata_file,
                 const std::string &sprites_file,
                 const std::vector<ClientVersionHint> &hints,
                 const std::filesystem::path &bundled_data_root = {});

  /**
   * Backward-compatible overload accepting a saved versions map pointer.
   */
  [[nodiscard]] static DetailedAssetDetection
  detectDetailed(const std::filesystem::path &client_path,
                 const std::string &metadata_file = {},
                 const std::string &sprites_file = {},
                 const std::map<uint32_t, Domain::ClientVersion> *versions = nullptr,
                 const std::filesystem::path &bundled_data_root = {});

  [[nodiscard]] static Domain::ClientAssetDetectionResult
  detect(const std::filesystem::path &client_path,
         const std::string &metadata_file,
         const std::string &sprites_file,
         const std::map<uint32_t, Domain::ClientVersion> *versions = nullptr);

  [[nodiscard]] static uint32_t
  detectVersion(const std::filesystem::path &folder,
                const std::map<uint32_t, Domain::ClientVersion> &versions);
};

} // namespace Services
} // namespace MapEditor
