#pragma once

#include "Domain/MapFormatProfile.h"
#include "UI/Dialogs/MapCompatibilityPopup.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

namespace MapEditor {

class ClientVersionManager;

namespace Domain {
class ChunkedMap;
class ClientVersion;
} // namespace Domain

namespace Services {
class ClientDataService;
class ClientVersionRegistry;
} // namespace Services

namespace AppLogic {

class MapLoadingService;

/**
 * Coordinates client asset diagnostics, client version matching for recent/SEC
 * maps, pending newly-created map profile tracking, second-map compatibility
 * verification (items version + workspace mapping intent), and
 * MapCompatibilityPopup state.
 */
class MapCompatibilityCoordinator {
public:
  struct Context {
    uint32_t current_client_index = 0;
    const Services::ClientDataService *existing_client_data = nullptr;
    const ClientVersionManager *version_manager = nullptr;
    bool deferred_load_pending = false;
  };

  MapCompatibilityCoordinator(const Services::ClientVersionRegistry &versions,
                              const MapLoadingService &loading_service);

  MapCompatibilityCoordinator(const MapCompatibilityCoordinator &) = delete;
  MapCompatibilityCoordinator &
  operator=(const MapCompatibilityCoordinator &) = delete;

  [[nodiscard]] static std::string
  formatMissingClientReason(const Domain::ClientVersion *cv, uint32_t index,
                            const std::filesystem::path &data_root);

  [[nodiscard]] uint32_t
  detectRecentClientIndex(const std::filesystem::path &path,
                          const std::filesystem::path &data_root) const;

  [[nodiscard]] uint32_t
  findFirstValidSrvClientIndex(const std::filesystem::path &data_root) const;

  [[nodiscard]] UI::MapCompatibilityResult
  checkCompatibility(uint32_t map_items_major, uint32_t map_items_minor,
                     uint32_t map_otbm_version,
                     const Domain::MapFormatProfile *incoming_profile,
                     const Context &ctx) const;

  /**
   * Probes OTBM header + sidecar profile for a second map and checks
   * compatibility against the active client and workspace mapping intent.
   * Shows the compatibility popup when incompatible and returns false.
   */
  [[nodiscard]] bool probeSecondMap(const std::filesystem::path &path,
                                    const Context &ctx,
                                    std::string *out_error = nullptr);

  /**
   * Applies any recorded pending profile for a newly-created empty map loaded
   * for the first time, restoring its format profile and ZoneStore.
   */
  void applyPendingCreatedProfile(const std::filesystem::path &path,
                                  Domain::ChunkedMap &map,
                                  bool deferred_load_pending);

  /**
   * Validates an already-loaded second map against the active workspace
   * mapping intent. Shows the compatibility popup and returns false on intent
   * mismatch; adds missing zone storage when the workspace requires zones.
   */
  [[nodiscard]] bool validateLoadedSecondMap(const std::filesystem::path &path,
                                             Domain::ChunkedMap &map,
                                             const Context &ctx);

  void recordPendingCreatedProfile(const std::filesystem::path &path,
                                   const Domain::MapFormatProfile &profile,
                                   bool deferred_load_pending);
  void pruneCancelledCompatProfile(bool deferred_load_pending);
  void clearTrackedCompatPopupProfile() noexcept {
    compat_popup_profile_key_.clear();
  }

  [[nodiscard]] UI::MapCompatibilityPopup &popup() noexcept {
    return compatibility_popup_;
  }

private:
  struct PendingCreatedProfile {
    Domain::MapFormatProfile profile;
    std::filesystem::file_time_type last_write_time{};
    uintmax_t file_size = 0;
  };

  [[nodiscard]] std::optional<Domain::MapFormatProfile>
  findPendingCreatedProfile(const std::filesystem::path &path, bool consume,
                            bool deferred_load_pending);
  void clearPendingCreatedProfile(const std::filesystem::path &path);
  void trackCompatPopupProfile(const std::filesystem::path &path);

  const Services::ClientVersionRegistry &versions_;
  const MapLoadingService &loading_service_;
  UI::MapCompatibilityPopup compatibility_popup_;
  std::unordered_map<std::string, PendingCreatedProfile>
      pending_created_profiles_;
  std::string compat_popup_profile_key_;
};

} // namespace AppLogic
} // namespace MapEditor
