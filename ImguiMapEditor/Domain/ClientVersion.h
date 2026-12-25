#pragma once

#include "Domain/ClientVersionTypes.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {

/**
 * Represents a supported Tibia client version
 * Contains version info, paths to client data files, feature flags, and dirty tracking
 */
class ClientVersion {
public:
  ClientVersion() = default;
  ClientVersion(uint32_t index, uint32_t version, const std::string &name,
                uint32_t otb_version);

  // Unique index (auto-assigned at creation, persistent across sessions)
  uint32_t getIndex() const { return index_; }
  void setIndex(uint32_t index) { index_ = index; }

  // Version identifiers
  uint32_t getVersion() const { return version_; }
  void setVersion(uint32_t v) { version_ = v; }
  const std::string &getName() const { return name_; }
  void setName(const std::string &v) { name_ = v; }
  uint32_t getOtbVersion() const { return otb_version_; }
  void setOtbVersion(uint32_t v) { otb_version_ = v; }
  uint32_t getOtbMajor() const { return otb_major_; } // Items major version

  // OTBM versions supported (raw 0..4 = OTBM 1..5)
  const std::vector<uint32_t> &getMapVersionsSupported() const {
    return map_versions_supported_;
  }
  void setMapVersionsSupported(const std::vector<uint32_t> &vers) {
    map_versions_supported_ = vers;
  }
  uint32_t getOtbmVersion() const {
    return map_versions_supported_.empty() ? 0 : map_versions_supported_[0];
  }

  void setOtbMajor(uint32_t major) { otb_major_ = major; }
  void setOtbmVersion(uint32_t ver) {
    if (ver >= kOtbmVersionMin && ver <= kOtbmVersionMax) {
      map_versions_supported_ = {ver};
    }
  }

  // File signatures (for validation)
  uint32_t getDatSignature() const { return dat_signature_; }
  uint32_t getSprSignature() const { return spr_signature_; }
  void setDatSignature(uint32_t sig) { dat_signature_ = sig; }
  void setSprSignature(uint32_t sig) { spr_signature_ = sig; }

  // Client data path (user-configured)
  const std::filesystem::path &getClientPath() const { return client_path_; }
  void setClientPath(const std::filesystem::path &path) { client_path_ = path; }

  // Configurable file names
  const std::string &getMetadataFile() const { return metadata_file_; }
  void setMetadataFile(const std::string &file) { metadata_file_ = file; }
  const std::string &getSpritesFile() const { return sprites_file_; }
  void setSpritesFile(const std::string &file) { sprites_file_ = file; }

  ItemDataSource getDataSource() const { return data_source_; }
  void setDataSource(ItemDataSource source) { data_source_ = source; }

  // DatFormat (auto-derived from version or explicitly configured)
  DatFormat getDatFormat() const { return dat_format_; }
  void setDatFormat(DatFormat fmt) { dat_format_ = fmt; }

  // Custom items database path (overrides auto-detection)
  const std::filesystem::path &getCustomItemsDbPath() const {
    return custom_items_db_path_;
  }
  void setCustomItemsDbPath(const std::filesystem::path &path) {
    custom_items_db_path_ = path;
  }

  // Custom items.xml path (overrides auto-detection)
  const std::filesystem::path &getCustomItemsXmlPath() const {
    return custom_items_xml_path_;
  }
  void setCustomItemsXmlPath(const std::filesystem::path &path) {
    custom_items_xml_path_ = path;
  }

  // Feature flags and explicit overrides
  bool isTransparent() const { return transparency_; }
  void setTransparent(bool v) { transparency_ = v; }

  bool isExtended() const { return extended_override_.value_or(false); }
  void setExtended(bool v) { extended_override_ = v; }
  std::optional<bool> getExtendedOverride() const { return extended_override_; }
  void setExtendedOverride(std::optional<bool> v) { extended_override_ = v; }

  bool hasFrameDurations() const { return frame_durations_override_.value_or(false); }
  void setFrameDurations(bool v) { frame_durations_override_ = v; }
  std::optional<bool> getFrameDurationsOverride() const {
    return frame_durations_override_;
  }
  void setFrameDurationsOverride(std::optional<bool> v) {
    frame_durations_override_ = v;
  }

  bool hasFrameGroups() const { return frame_groups_override_.value_or(false); }
  void setFrameGroups(bool v) { frame_groups_override_ = v; }
  std::optional<bool> getFrameGroupsOverride() const {
    return frame_groups_override_;
  }
  void setFrameGroupsOverride(std::optional<bool> v) {
    frame_groups_override_ = v;
  }

  void clearFeatureOverrides() {
    extended_override_.reset();
    frame_durations_override_.reset();
    frame_groups_override_.reset();
  }

  // Feature resolution: explicit overrides always win (allowing users to disable
  // flags even on >= 960/1050/1057); otherwise defaults from DatFormat / version.
  bool supportsExtendedSprites() const {
    if (extended_override_.has_value()) {
      return *extended_override_;
    }
    if (dat_format_ != DatFormat::Unknown) {
      return static_cast<uint8_t>(dat_format_) >=
             static_cast<uint8_t>(DatFormat::Format96);
    }
    return version_ >= 960 || version_ == 1000;
  }

  bool supportsFrameDurations() const {
    if (frame_durations_override_.has_value()) {
      return *frame_durations_override_;
    }
    if (dat_format_ != DatFormat::Unknown) {
      return static_cast<uint8_t>(dat_format_) >=
             static_cast<uint8_t>(DatFormat::Format1050);
    }
    return version_ >= 1050 || version_ == 1000;
  }

  bool supportsFrameGroups() const {
    if (frame_groups_override_.has_value()) {
      return *frame_groups_override_;
    }
    if (dat_format_ != DatFormat::Unknown) {
      return static_cast<uint8_t>(dat_format_) >=
             static_cast<uint8_t>(DatFormat::Format1057);
    }
    return version_ >= 1057 || version_ == 1000;
  }

  // Path helpers (resolves relative subpaths against client_path_)
  std::filesystem::path getDatPath() const;
  std::filesystem::path getSprPath() const;
  std::filesystem::path getResolvedDatPath() const;
  std::filesystem::path getResolvedSprPath() const;
  std::filesystem::path getCatalogPath() const;
  std::filesystem::path getAppearancesPath() const;
  std::filesystem::path getItemMetadataPath(
      std::optional<ItemDataSource> source_override = std::nullopt,
      const std::filesystem::path &data_root = {}) const;

  // Configuration and file validation
  bool isConfigured() const;
  bool hasValidPaths() const;
  bool validateFiles(const std::filesystem::path &data_root = {}) const;

  // Default client flag
  bool isDefault() const { return is_default_; }
  void setDefault(bool is_default) { is_default_ = is_default; }

  // Data directory and description
  // setDataDirectory normalizes paths like "data/1098" or absolute paths ending
  // in "/data/<version>" to just the final segment (e.g., "1098").
  const std::string &getDataDirectory() const { return data_directory_; }
  void setDataDirectory(const std::string &dir) {
    const std::filesystem::path p = Utils::toUtf8Path(dir);
    if (p.has_parent_path() && p.parent_path().filename() == "data") {
      data_directory_ = Utils::fromUtf8Path(p.filename());
    } else {
      data_directory_ = dir;
    }
  }

  // Resolve the version-specific data directory to an existing path.
  // Uses data_root when supplied, otherwise falls back to cwd / "data".
  std::filesystem::path resolveDataPath(
      const std::filesystem::path &data_root = {}) const;

  // Auto-detect data directory: checks if <data_root>/[version]/ exists
  void autoDetectDataDirectory(const std::filesystem::path &data_root = {});

  const std::string &getDescription() const { return description_; }
  void setDescription(const std::string &desc) { description_ = desc; }

  // Dirty tracking (backup/restore for undo in editor)
  bool isDirty() const { return is_dirty_; }
  void markDirty() { is_dirty_ = true; }
  void clearDirty() { is_dirty_ = false; }
  void backup();
  void restore();

private:
  std::filesystem::path resolveClientSubpath(const std::string &file_or_path) const;

  uint32_t index_ = 0;
  uint32_t version_ = 0;
  std::string name_;
  uint32_t otb_version_ = 0;
  uint32_t otb_major_ = 0;
  std::vector<uint32_t> map_versions_supported_;
  uint32_t dat_signature_ = 0;
  uint32_t spr_signature_ = 0;
  std::filesystem::path client_path_;
  std::string data_directory_;
  std::string description_;
  std::string metadata_file_;
  std::string sprites_file_;
  ItemDataSource data_source_ = ItemDataSource::OTB;
  bool is_default_ = false;
  DatFormat dat_format_ = DatFormat::Unknown;
  bool transparency_ = false;
  std::optional<bool> extended_override_;
  std::optional<bool> frame_durations_override_;
  std::optional<bool> frame_groups_override_;
  bool is_dirty_ = false;
  std::filesystem::path custom_items_db_path_;
  std::filesystem::path custom_items_xml_path_;

  struct BackupData {
    uint32_t version = 0;
    std::string name;
    uint32_t otb_version = 0;
    uint32_t otb_major = 0;
    std::vector<uint32_t> map_versions_supported;
    uint32_t dat_signature = 0;
    uint32_t spr_signature = 0;
    std::filesystem::path client_path;
    std::string data_directory;
    std::string description;
    std::string metadata_file;
    std::string sprites_file;
    ItemDataSource data_source = ItemDataSource::OTB;
    bool is_default = false;
    bool transparency = false;
    std::optional<bool> extended_override;
    std::optional<bool> frame_durations_override;
    std::optional<bool> frame_groups_override;
    DatFormat dat_format = DatFormat::Unknown;
    std::filesystem::path custom_items_db_path;
    std::filesystem::path custom_items_xml_path;
  } backup_data_;
};

} // namespace Domain
} // namespace MapEditor
