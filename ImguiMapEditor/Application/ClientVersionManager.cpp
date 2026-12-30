#include "ClientVersionManager.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/StoragePaths.h"
#include <format>
#include <spdlog/spdlog.h>

namespace MapEditor {

void ClientVersionManager::setClientData(
    std::unique_ptr<Services::ClientDataService> data) {
  client_data_ = std::move(data);
  spdlog::info("ClientVersionManager: Client data set ({})",
               client_data_ ? "valid" : "null");
}

void ClientVersionManager::setSpriteManager(
    std::unique_ptr<Services::SpriteManager> sprites) {
  sprite_manager_ = std::move(sprites);
  last_reported_failed_sprites_ = 0u;
  last_sprite_error_report_time_ = {};
  has_reported_sprite_errors_ = false;
  spdlog::info("ClientVersionManager: Sprite manager set ({})",
               sprite_manager_ ? "valid" : "null");
}

void ClientVersionManager::setSecondaryClient(
    std::unique_ptr<Services::SecondaryClientData> secondary) {
  secondary_client_ = std::move(secondary);
  spdlog::info("ClientVersionManager: Secondary client set ({})",
               secondary_client_ ? "valid" : "null");
}

void ClientVersionManager::setLoadedClientSnapshot(
    uint32_t client_index, const Domain::ClientVersion &snapshot) {
  loaded_client_index_ = client_index;
  loaded_client_snapshot_ = snapshot;
  spdlog::info("ClientVersionManager: Recorded loaded client snapshot #{} ({})",
               client_index, snapshot.getName());
}

void ClientVersionManager::setWorkspaceMappingIntent(
    const Domain::MapFormatProfile &intent) {
  workspace_mapping_intent_ = intent;
  spdlog::info(
      "ClientVersionManager: Locked workspace mapping intent (otbm={}, spawn={}, zones='{}')",
      Domain::toRawOtbmVersion(intent.otbm_version),
      intent.usesSplitSpawns() ? "split" : "unified",
      intent.zone_system_id.empty() ? "none" : intent.zone_system_id);
}

void ClientVersionManager::update(Core::UserFeedback::IFeedbackSink *feedback) {
  if (!sprite_manager_) {
    return;
  }
  sprite_manager_->processAsyncLoads();
  if (!feedback) {
    return;
  }

  const size_t failed = sprite_manager_->getFailedLoadCount();
  if (failed <= last_reported_failed_sprites_) {
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  constexpr auto kSpriteErrorReportDebounce = std::chrono::seconds{2};
  if (has_reported_sprite_errors_ &&
      (now - last_sprite_error_report_time_) < kSpriteErrorReportDebounce) {
    return;
  }

  const size_t delta = failed - last_reported_failed_sprites_;
  last_reported_failed_sprites_ = failed;
  last_sprite_error_report_time_ = now;
  has_reported_sprite_errors_ = true;

  feedback->postStatus({
      .severity = Core::UserFeedback::Severity::Warning,
      .summary =
          (delta == failed)
              ? std::format(
                    "{} client sprite{} failed to load (open log for details).",
                    failed, failed == 1u ? "" : "s")
              : std::format("{} client sprite{} failed to load (+{} new).",
                            failed, failed == 1u ? "" : "s", delta),
      .source = "Sprites",
      .record_in_log = true,
  });
}

void ClientVersionManager::clearSecondaryClient() {
  if (sprite_manager_) {
    sprite_manager_->setSecondarySpriteSource(nullptr);
  }
  if (secondary_client_) {
    spdlog::info("ClientVersionManager: Clearing secondary client");
    secondary_client_->clear();
    secondary_client_.reset();
  }
}

void ClientVersionManager::releaseAll() {
  spdlog::info("ClientVersionManager: Releasing all resources");

  if (sprite_manager_) {
    sprite_manager_->setSecondarySpriteSource(nullptr);
  }
  clearSecondaryClient();

  // Destroy client data first, as it contains ItemTypes that hold raw pointers
  // (cached_sprite_region) to resources owned by SpriteManager (AtlasManager).
  if (client_data_) {
    client_data_.reset();
  }

  if (sprite_manager_) {
    sprite_manager_.reset();
  }

  loaded_client_snapshot_.reset();
  workspace_mapping_intent_.reset();
  loaded_client_index_ = 0;
  last_reported_failed_sprites_ = 0u;
  last_sprite_error_report_time_ = {};
  has_reported_sprite_errors_ = false;

  spdlog::info("ClientVersionManager: All resources released");
}

bool ClientVersionManager::preflightTargetClient(
    const Services::ClientVersionRegistry &registry,
    uint32_t target_client_index, std::string *out_error) {
  const auto *target = registry.getVersion(target_client_index);
  if (!target) {
    if (out_error) {
      *out_error = std::format(
          "Cannot switch client: profile #{} does not exist.",
          target_client_index);
    }
    return false;
  }

  const auto data_root = registry.getStoragePaths().getBundledDataDir();
  if (!target->isConfigured() || !target->validateFiles(data_root)) {
    const std::string display_name =
        target->getName().empty()
            ? std::format("Client #{}", target_client_index)
            : target->getName();
    if (out_error) {
      *out_error = std::format(
          "Cannot switch to '{}': required client files are missing or "
          "unconfigured. Open maps remain untouched.",
          display_name);
    }
    return false;
  }

  return true;
}

} // namespace MapEditor
