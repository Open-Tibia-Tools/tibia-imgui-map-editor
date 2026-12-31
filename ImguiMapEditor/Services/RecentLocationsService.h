#pragma once

#include "Core/Config.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace MapEditor {
namespace Services {

class ConfigService;

/**
 * Entry for a recently used map.
 */
struct RecentEntry {
    std::filesystem::path path;
    uint32_t client_index = 0;
    std::chrono::system_clock::time_point last_used;

    // For sorting by most recent
    bool operator<(const RecentEntry& other) const {
        return last_used > other.last_used;
    }
};

/**
 * Service for tracking recent maps.
 */
class RecentLocationsService {
public:
    RecentLocationsService() = default;

    // Recent maps
    void addRecentMap(const std::filesystem::path& path, uint32_t index);
    bool removeRecentMap(const std::filesystem::path& path);
    size_t removeMissingRecentMaps();
    [[nodiscard]] const std::vector<RecentEntry>& getRecentMaps() const { return recent_maps_; }
    void clearRecentMaps() { recent_maps_.clear(); }

    // Persistence
    void loadFromConfig(const ConfigService& config);
    void saveToConfig(ConfigService& config) const;

private:
    std::vector<RecentEntry> recent_maps_;

    static constexpr size_t MAX_RECENT_MAPS = Config::Data::MAX_RECENT_MAPS;
};

} // namespace Services
} // namespace MapEditor
