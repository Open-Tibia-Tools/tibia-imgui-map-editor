#pragma once
#include "Domain/ClientVersion.h"
#include "Domain/MapFormatProfile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientData.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace MapEditor {
namespace Core::UserFeedback {
class IFeedbackSink;
}
namespace Services {
class ClientVersionRegistry;
}

/**
 * Owns loaded client data resources (ClientDataService, SpriteManager,
 * SecondaryClientData), workspace mapping intent, and target-client preflight.
 * Switch/close flow orchestration lives in AppLogic::CloseFlowCoordinator.
 */
class ClientVersionManager {
public:
  // Resource ownership - take ownership of loaded resources
  void setClientData(std::unique_ptr<Services::ClientDataService> data);
  void setSpriteManager(std::unique_ptr<Services::SpriteManager> sprites);
  void
  setSecondaryClient(std::unique_ptr<Services::SecondaryClientData> secondary);

  // Snapshot of the currently loaded client profile (for reload detection)
  void setLoadedClientSnapshot(uint32_t client_index,
                               const Domain::ClientVersion &snapshot);
  [[nodiscard]] uint32_t getLoadedClientIndex() const {
    return loaded_client_index_;
  }
  [[nodiscard]] const Domain::ClientVersion *getLoadedClientSnapshot() const {
    return loaded_client_snapshot_.has_value() ? &(*loaded_client_snapshot_)
                                               : nullptr;
  }
  [[nodiscard]] bool hasLoadedClientSnapshot() const {
    return loaded_client_snapshot_.has_value();
  }

  // Strict per-workspace mapping intent (locked on first opened/created map,
  // cleared on releaseAll() when all maps close or client switches).
  void setWorkspaceMappingIntent(const Domain::MapFormatProfile &intent);
  [[nodiscard]] const std::optional<Domain::MapFormatProfile> &
  getWorkspaceMappingIntent() const noexcept {
    return workspace_mapping_intent_;
  }
  [[nodiscard]] bool hasWorkspaceMappingIntent() const noexcept {
    return workspace_mapping_intent_.has_value();
  }

  // Accessors (non-owning pointers for external use)
  Services::ClientDataService *getClientData() const {
    return client_data_.get();
  }
  Services::SpriteManager *getSpriteManager() const {
    return sprite_manager_.get();
  }
  Services::SecondaryClientData *getSecondaryClient() const {
    return secondary_client_.get();
  }

  // Check if resources are loaded
  bool hasClientData() const { return client_data_ != nullptr; }
  bool hasSecondaryClient() const { return secondary_client_ != nullptr; }

  /**
   * Update resources per frame (drives async sprite loading and posts
   * debounced sprite-load failure telemetry when a feedback sink is provided).
   */
  void update(Core::UserFeedback::IFeedbackSink *feedback = nullptr);

  // Clear secondary client
  void clearSecondaryClient();

  // Release all owned client resources and reset loaded snapshot & intent
  void releaseAll();

  /**
   * Phase 1 (Preflight): validate target client profile exists and its files
   * pass validation before prompting or closing any open sessions.
   */
  [[nodiscard]] static bool
  preflightTargetClient(const Services::ClientVersionRegistry &registry,
                        uint32_t target_client_index,
                        std::string *out_error = nullptr);

private:
  std::unique_ptr<Services::ClientDataService> client_data_;
  std::unique_ptr<Services::SpriteManager> sprite_manager_;
  std::unique_ptr<Services::SecondaryClientData> secondary_client_;
  std::optional<Domain::ClientVersion> loaded_client_snapshot_;
  std::optional<Domain::MapFormatProfile> workspace_mapping_intent_;
  uint32_t loaded_client_index_ = 0;
  size_t last_reported_failed_sprites_ = 0;
  std::chrono::steady_clock::time_point last_sprite_error_report_time_{};
  bool has_reported_sprite_errors_ = false;
};

} // namespace MapEditor
