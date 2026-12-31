#pragma once

#include "UI/DTOs/ClientInfo.h"
#include "UI/DTOs/RecentMapEntry.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/Startup/AvailableClientsPanel.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ClientVersion;
} // namespace Domain

namespace IO {
struct OtbmResult;
} // namespace IO

namespace Services {
class ClientVersionRegistry;
class ConfigService;
} // namespace Services

namespace Presentation {

struct StartupClientCompatibility {
  UI::ClientInfo client_info;
  bool client_not_configured = false;
  bool signature_mismatch = false;
  std::string mismatch_message;
  bool load_enabled = false;
  std::string status_message;
};

struct SecFolderProbeResult {
  enum class Status {
    Valid,
    Unreadable,
    NoSecFiles,
  };

  Status status = Status::NoSecFiles;
  UI::SelectedMapInfo map_info;
  std::string error_message;
};

struct ClearMissingRecentResult {
  bool selected_was_missing = false;
  int updated_selected_index = -1;
};

/**
 * Owns startup catalog caching (recent maps & client rows) plus map probing,
 * client auto-matching, and map-to-client compatibility evaluation.
 */
class StartupDashboardService {
public:
  StartupDashboardService(Services::ConfigService &config,
                          Services::ClientVersionRegistry &registry);

  [[nodiscard]] const std::vector<UI::RecentMapEntry> &
  getRecentMaps() const noexcept {
    return cached_recent_maps_;
  }

  void refreshRecentMapsCache();

  [[nodiscard]] int stageBrowsedMap(const std::filesystem::path &path);
  bool evictStagedBrowsedMap(const std::filesystem::path &path);

  [[nodiscard]] std::vector<UI::ClientRowCache> buildClientRows() const;

  [[nodiscard]] const Domain::ClientVersion *
  autoMatchClient(const std::filesystem::path &map_path,
                  const UI::SelectedMapInfo &map_info) const;

  [[nodiscard]] static StartupClientCompatibility
  evaluateCompatibility(const Domain::ClientVersion *client,
                        const UI::SelectedMapInfo &map_info,
                        const std::filesystem::path &data_root = {});

  [[nodiscard]] bool
  removeRecentMap(const std::filesystem::path &path,
                  const std::filesystem::path &selected_map_path);

  [[nodiscard]] ClearMissingRecentResult
  clearMissingRecentMaps(const std::filesystem::path &selected_map_path);

  [[nodiscard]] static UI::SelectedMapInfo
  buildSelectedMapInfo(const std::filesystem::path &path,
                       const IO::OtbmResult &otbm_result,
                       const Services::ClientVersionRegistry &registry);

  [[nodiscard]] static UI::SelectedMapInfo
  peekSelectedMapInfo(const std::filesystem::path &path,
                      const Services::ClientVersionRegistry &registry);

  [[nodiscard]] static UI::SelectedMapInfo
  makeSecMapInfo(const std::filesystem::path &folder);

  [[nodiscard]] static SecFolderProbeResult
  probeSecMapFolder(const std::filesystem::path &folder);

private:
  [[nodiscard]] static UI::RecentMapEntry
  buildRecentMapEntry(const std::filesystem::path &path, bool ephemeral);

  Services::ConfigService &config_;
  Services::ClientVersionRegistry &registry_;
  std::optional<std::filesystem::path> staged_browsed_path_;
  std::vector<UI::RecentMapEntry> cached_recent_maps_;
};

} // namespace Presentation
} // namespace MapEditor
