#pragma once
#include "Domain/MapFormatProfile.h"
#include "UI/Utils/UIUtils.h"
#include <cstdint>
#include <filesystem>
#include <string>


namespace MapEditor {
namespace UI {

/**
 * Compatibility check result for second map loading.
 */
struct MapCompatibilityResult {
  bool compatible = true;

  // Map info (from OTBM header)
  uint32_t map_items_major = 0;
  uint32_t map_items_minor = 0;
  std::string map_name;

  // Current client info
  uint32_t client_items_major = 0;
  uint32_t client_items_minor = 0;
  uint32_t client_version = 0;

  std::string error_message;

  // Workspace mapping intent mismatch details (spawn mode / zone system)
  Domain::SpawnStorageMode expected_spawn_mode = Domain::SpawnStorageMode::Unified;
  Domain::SpawnStorageMode incoming_spawn_mode = Domain::SpawnStorageMode::Unified;
  std::string expected_zone_system;
  std::string incoming_zone_system;
  bool intent_mismatch = false;
};

/**
 * Modal popup shown when loading an incompatible second map.
 *
 * Provides 3 options:
 * - Cancel: Don't load the map
 * - Force Load: Load with current client (may display incorrectly)
 * - Configure / Switch Client: Open Client Configuration to configure or switch clients
 */
class MapCompatibilityPopup {
public:
  enum class Result { None, Cancel, ForceLoad, LoadWithNewClient };

  MapCompatibilityPopup() = default;

  void show(const MapCompatibilityResult &compat,
            const std::filesystem::path &map_path);
  void render();

  bool isOpen() const { return is_open_; }
  bool hasResult() const { return result_ != Result::None; }
  Result consumeResult();

  const std::filesystem::path &getMapPath() const { return map_path_; }
  [[nodiscard]] bool isIntentMismatch() const noexcept {
    return compat_info_.intent_mismatch;
  }

private:
  bool is_open_ = false;
  bool should_focus_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
  Result result_ = Result::None;
  MapCompatibilityResult compat_info_;
  std::filesystem::path map_path_;
};

} // namespace UI
} // namespace MapEditor
