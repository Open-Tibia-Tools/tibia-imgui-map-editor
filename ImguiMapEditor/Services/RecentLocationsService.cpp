#include "Services/RecentLocationsService.h"

#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <ctime>
#include <string>

#include <toml++/toml.hpp>

namespace MapEditor {
namespace Services {

void RecentLocationsService::addRecentMap(const std::filesystem::path& path, uint32_t index) {
    const std::string target_key = Utils::pathComparisonKey(path);
    recent_maps_.erase(
        std::remove_if(recent_maps_.begin(), recent_maps_.end(),
            [&path, &target_key](const RecentEntry& e) {
                if (!target_key.empty()) {
                    return Utils::pathComparisonKey(e.path) == target_key;
                }
                return e.path == path;
            }),
        recent_maps_.end());

    RecentEntry entry;
    entry.path = path;
    entry.client_index = index;
    entry.last_used = std::chrono::system_clock::now();
    recent_maps_.insert(recent_maps_.begin(), std::move(entry));

    if (recent_maps_.size() > MAX_RECENT_MAPS) {
        recent_maps_.resize(MAX_RECENT_MAPS);
    }
}

bool RecentLocationsService::removeRecentMap(const std::filesystem::path& path) {
    const std::string target_key = Utils::pathComparisonKey(path);
    const size_t before = recent_maps_.size();
    recent_maps_.erase(
        std::remove_if(recent_maps_.begin(), recent_maps_.end(),
            [&path, &target_key](const RecentEntry& e) {
                if (!target_key.empty()) {
                    return Utils::pathComparisonKey(e.path) == target_key;
                }
                return e.path == path;
            }),
        recent_maps_.end());
    return recent_maps_.size() != before;
}

size_t RecentLocationsService::removeMissingRecentMaps() {
    const size_t before = recent_maps_.size();
    recent_maps_.erase(
        std::remove_if(recent_maps_.begin(), recent_maps_.end(),
            [](const RecentEntry& e) {
                return Utils::isConfirmedMissingPath(e.path);
            }),
        recent_maps_.end());
    return before - recent_maps_.size();
}

void RecentLocationsService::loadFromConfig(const ConfigService& config) {
    recent_maps_.clear();

    const auto* maps_array = getConfigArray(config, "recent_maps");
    if (!maps_array) {
        return;
    }

    for (const auto& node : *maps_array) {
        const auto* entry = node.as_table();
        if (!entry) {
            continue;
        }
        const auto path_opt = (*entry)["path"].value<std::string>();
        const auto index_opt = (*entry)["client_index"].value<int64_t>();
        if (!path_opt || !index_opt) {
            continue;
        }

        RecentEntry e;
        e.path = Utils::toUtf8Path(*path_opt);
        e.client_index = (*index_opt >= 0) ? static_cast<uint32_t>(*index_opt) : 0u;
        if (const auto ts_opt = (*entry)["timestamp"].value<int64_t>()) {
            e.last_used = std::chrono::system_clock::from_time_t(
                static_cast<std::time_t>(*ts_opt));
        } else {
            e.last_used = std::chrono::system_clock::now();
        }
        recent_maps_.push_back(std::move(e));
    }
}

void RecentLocationsService::saveToConfig(ConfigService& config) const {
    if (recent_maps_.empty()) {
        config.remove("recent_maps");
        return;
    }

    toml::array maps_array;
    for (const auto& e : recent_maps_) {
        toml::table entry;
        entry.insert("path", Utils::fromUtf8Path(e.path));
        entry.insert("client_index", static_cast<int64_t>(e.client_index));
        entry.insert("timestamp", static_cast<int64_t>(
            std::chrono::system_clock::to_time_t(e.last_used)));
        maps_array.push_back(std::move(entry));
    }
    setConfigArray(config, "recent_maps", std::move(maps_array));
}

} // namespace Services
} // namespace MapEditor
