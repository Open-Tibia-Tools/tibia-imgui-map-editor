#pragma once
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/SprReader.h"
#include "SecondaryClientConstants.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace MapEditor::Services {

class ClientVersionRegistry;
class ConfigService;

/**
 * Worker-safe value snapshot of ClientVersionRegistry needed by
 * SecondaryClientData::loadFromFolder(...) on a background thread.
 */
struct SecondaryClientRegistrySnapshot {
    std::map<uint32_t, Domain::ClientVersion> versions;
    std::filesystem::path bundled_data_dir;

    [[nodiscard]] static SecondaryClientRegistrySnapshot capture(
        const ClientVersionRegistry& registry);
};

/**
 * Result of loading a secondary client.
 */
struct SecondaryClientResult {
    bool success = false;
    bool cancelled = false;
    std::string error;
    uint32_t client_version = 0;
    size_t item_count = 0;
    size_t sprite_count = 0;
};

/**
 * Manages secondary client data for cross-version item visualization.
 */
class SecondaryClientData {
public:
    SecondaryClientData() = default;
    ~SecondaryClientData() = default;

    // Non-copyable
    SecondaryClientData(const SecondaryClientData&) = delete;
    SecondaryClientData& operator=(const SecondaryClientData&) = delete;

    /**
     * Load secondary client from a folder containing client files
     * (either Tibia.dat/Tibia.spr/items.otb or Protobuf assets/).
     */
    SecondaryClientResult loadFromFolder(
        const std::filesystem::path& folder_path,
        const ClientVersionRegistry& registry);

    SecondaryClientResult loadFromFolder(
        const std::filesystem::path& folder_path,
        const SecondaryClientRegistrySnapshot& registry_snapshot,
        const std::function<bool()>& is_cancelled = {});

    bool isLoaded() const { return loaded_; }
    bool isActive() const { return loaded_ && active_; }
    void setActive(bool active) { active_ = active; }

    float getTintIntensity() const { return tint_intensity_; }
    void setTintIntensity(float intensity) { tint_intensity_ = std::clamp(intensity, 0.0f, 1.0f); }

    float getAlphaMultiplier() const { return alpha_multiplier_; }
    void setAlphaMultiplier(float alpha) { alpha_multiplier_ = std::clamp(alpha, 0.3f, 1.0f); }

    uint32_t getClientVersion() const { return client_version_; }
    const std::filesystem::path& getFolderPath() const { return folder_path_; }

    const Domain::ItemType* getItemTypeByServerId(uint32_t server_id) const;

    IO::SprReader* getSpriteReader() { return spr_reader_.get(); }
    const IO::SprReader* getSpriteReader() const { return spr_reader_.get(); }

    IO::ISpriteSource* getSpriteSource() { return sprite_source_.get(); }
    const IO::ISpriteSource* getSpriteSource() const { return sprite_source_.get(); }
    std::shared_ptr<IO::ISpriteSource> getSpriteSourceShared() const { return sprite_source_; }

    [[nodiscard]] size_t getItemCount() const noexcept {
        return item_store_.getItemCount();
    }

    void loadSettingsFromConfig(const ConfigService& config);
    void saveSettingsToConfig(ConfigService& config) const;
    void clear();

private:
    SecondaryClientResult loadProtobufFromFolder(
        const std::filesystem::path& folder_path,
        const std::filesystem::path& catalog_path,
        const SecondaryClientRegistrySnapshot& registry_snapshot,
        const std::function<bool()>& is_cancelled);

    bool loaded_ = false;
    bool active_ = true;
    float tint_intensity_ = 0.7f;
    float alpha_multiplier_ = 1.0f;
    uint32_t client_version_ = 0;
    std::filesystem::path folder_path_;

    Domain::ItemDefinitionStore item_store_;
    std::shared_ptr<IO::ISpriteSource> sprite_source_;
    std::shared_ptr<IO::SprReader> spr_reader_;
};

} // namespace MapEditor::Services
