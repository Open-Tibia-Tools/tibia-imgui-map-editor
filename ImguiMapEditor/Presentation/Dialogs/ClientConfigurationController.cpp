#include "ClientConfigurationController.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <sstream>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Presentation {

namespace {

constexpr const char* kAutoProps[] = {
    "metadataFile", "spritesFile", "datSignature", "sprSignature",
    "transparency", "extended",  "frameDurations", "frameGroups",
};
constexpr size_t kAutoCount = sizeof(kAutoProps) / sizeof(kAutoProps[0]);

bool isAutoProp(const char* name) {
    for (size_t i = 0; i < kAutoCount; ++i)
        if (std::strcmp(kAutoProps[i], name) == 0) return true;
    return false;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string dataSourceToString(Domain::ItemDataSource ds) {
    switch (ds) {
        case Domain::ItemDataSource::OTB: return "OTB";
        case Domain::ItemDataSource::SRV: return "SRV";
        case Domain::ItemDataSource::DAT: return "DAT";
        case Domain::ItemDataSource::Protobuf: return "Protobuf";
        default: return "Unknown";
    }
}

} // namespace

// === Session lifecycle ===

void ClientConfigurationController::open(Services::ClientVersionRegistry& registry,
                                         Services::ConfigService& config) {
    registry_ = &registry;
    config_ = &config;
    is_open_ = true;
    has_saved_changes_ = false;
    active_client_index_ = 0;
    search_buf_[0] = '\0';
    search_filter_.clear();
    pending_deleted_.clear();
    pending_created_.clear();
    original_default_index_ = registry_->getDefaultVersion();

    auto config_path = registry_->getConfigPath();
    if (config_path.empty()) {
        config_path = std::filesystem::current_path() / "data" / "clients_saved.json";
        registry_->setConfigPath(config_path);
    }

    if (std::filesystem::exists(config_path)) {
        auto [versions, default_ver] = Services::ClientVersionPersistence::loadFromJson(config_path);
        for (auto& [index, cv] : versions) {
            if (!registry_->getVersion(index))
                registry_->addClient(cv);
        }
        if (!versions.empty())
            registry_->setNextIndex(versions.rbegin()->first);
        if (default_ver != 0 && registry_->getDefaultVersion() == 0 &&
            registry_->getVersion(default_ver)) {
            registry_->setDefaultVersion(default_ver);
        }
    }

    original_default_index_ = registry_->getDefaultVersion();

    for (const auto& [num, _] : registry_->getVersionsMap()) {
        if (auto* cv = registry_->getVersion(num)) {
            cv->backup();
        }
    }

    if (registry_->getDefaultVersion() > 0)
        active_client_index_ = registry_->getDefaultVersion();
    else if (!registry_->getVersionsMap().empty())
        active_client_index_ = registry_->getVersionsMap().begin()->first;

    populateVersionData();

    if (active_client_index_ != 0) {
        if (auto* cv = registry_->getVersion(active_client_index_)) {
            syncFromClient(*cv);
        }
    }
}

void ClientConfigurationController::close() {
    is_open_ = false;
    if (has_saved_changes_ && on_change_) {
        has_saved_changes_ = false;
        on_change_();
    }
}

// === Selection ===

void ClientConfigurationController::selectClient(uint32_t index) {
    if (index == active_client_index_) return;
    active_client_index_ = index;
    if (index == 0) return;
    if (auto* cv = registry_->getVersion(index)) {
        if (!cv->isDirty()) cv->backup();
        syncFromClient(*cv);
    }
}

void ClientConfigurationController::setDefaultClient(uint32_t version_index) {
    if (!registry_) return;
    if (version_index != 0 && !registry_->getVersion(version_index)) return;

    const uint32_t prev_default = registry_->getDefaultVersion();
    if (prev_default != version_index) {
        if (prev_default != 0) {
            if (auto* prev_cv = registry_->getVersion(prev_default)) {
                prev_cv->markDirty();
            }
        }
        registry_->setDefaultVersion(version_index);
        if (version_index != 0) {
            if (auto* next_cv = registry_->getVersion(version_index)) {
                next_cv->markDirty();
            }
        }
    }

    if (active_client_index_ != 0) {
        is_default_bool_ = (registry_->getDefaultVersion() == active_client_index_);
    } else {
        is_default_bool_ = false;
    }
}

// === CRUD ===

void ClientConfigurationController::addClient() {
    std::string new_name = "New Client";
    int counter = 1;
    for (bool unique = false; !unique;) {
        unique = true;
        for (const auto& [num, ver] : registry_->getVersionsMap()) {
            if (ver.getName() == new_name) {
                new_name = "New Client " + std::to_string(counter++);
                unique = false;
                break;
            }
        }
    }

    uint32_t new_index = registry_->nextIndex();
    Domain::ClientVersion cv(new_index, 0, new_name, 0);
    cv.setDataSource(Domain::ItemDataSource::OTB);
    cv.markDirty();

    registry_->addClient(cv);
    registry_->backupVersion(new_index);
    pending_created_.insert(new_index);
    populateVersionData();
    selectClient(new_index);
}

void ClientConfigurationController::duplicateClient() {
    duplicateClient(active_client_index_);
}

void ClientConfigurationController::duplicateClient(uint32_t from_index) {
    if (from_index == 0) return;
    auto* src = registry_->getVersion(from_index);
    if (!src) return;

    std::string new_name = src->getName() + " (Copy)";
    uint32_t new_index = registry_->nextIndex();

    Domain::ClientVersion clone(new_index, src->getVersion(), new_name, src->getOtbVersion());
    clone.setDescription(src->getDescription());
    clone.setDataDirectory(src->getDataDirectory());
    clone.setClientPath(src->getClientPath());
    clone.setOtbMajor(src->getOtbMajor());
    clone.setMapVersionsSupported(src->getMapVersionsSupported());
    clone.setDatSignature(src->getDatSignature());
    clone.setSprSignature(src->getSprSignature());
    clone.setMetadataFile(src->getMetadataFile());
    clone.setSpritesFile(src->getSpritesFile());
    clone.setTransparent(src->isTransparent());
    clone.setExtended(src->isExtended());
    clone.setFrameDurations(src->hasFrameDurations());
    clone.setFrameGroups(src->hasFrameGroups());
    clone.setDataSource(src->getDataSource());
    clone.setDatFormat(src->getDatFormat());
    clone.setCustomItemsDbPath(src->getCustomItemsDbPath());
    clone.setDefault(false);
    clone.markDirty();

    registry_->addClient(clone);
    registry_->backupVersion(new_index);
    pending_created_.insert(new_index);
    populateVersionData();
    selectClient(new_index);
}

void ClientConfigurationController::deleteClient(uint32_t index) {
    if (index == 0) return;
    pending_deleted_.insert(index);
    clearPropertyStates(index);
    populateVersionData();
    if (active_client_index_ == index) {
        active_client_index_ = 0;
        if (!filtered_versions_.empty())
            selectClient(filtered_versions_[0]);
    }
}

// === Persistence ===

bool ClientConfigurationController::saveAll() {
    if (!registry_) return false;
    if (!validateBeforeSave()) return false;

    auto versions = registry_->getVersionsMap();
    uint32_t default_ver = registry_->getDefaultVersion();

    for (auto index : pending_deleted_) {
        versions.erase(index);
        if (default_ver == index) default_ver = 0;
    }

    if (!Services::ClientVersionPersistence::saveToJson(
            registry_->getConfigPath(), versions, default_ver)) {
        spdlog::error("Failed to save clients_saved.json");
        return false;
    }

    for (auto index : pending_deleted_)
        registry_->removeClient(index);

    for (const auto& [num, _] : registry_->getVersionsMap()) {
        if (auto* cv = registry_->getVersion(num)) {
            cv->clearDirty();
            cv->backup();
        }
    }
    for (const auto& [num, _] : registry_->getVersionsMap())
        markAllPendingAsSaved(num);

    pending_deleted_.clear();
    pending_created_.clear();
    original_default_index_ = registry_->getDefaultVersion();

    auto old_path = std::filesystem::current_path() / "data" / "configured_clients.json";
    if (std::filesystem::exists(old_path)) {
        std::error_code ec;
        std::filesystem::remove(old_path, ec);
    }

    has_saved_changes_ = true;
    if (on_change_) {
        on_change_();
        has_saved_changes_ = false;
    }

    return true;
}

void ClientConfigurationController::discardChanges() {
    for (auto id : pending_created_)
        registry_->removeClient(id);
    pending_created_.clear();

    for (const auto& [num, _] : registry_->getVersionsMap()) {
        if (auto* cv = registry_->getVersion(num)) {
            if (cv->isDirty()) { cv->restore(); cv->clearDirty(); }
        }
    }
    registry_->setDefaultVersion(original_default_index_);
    pending_deleted_.clear();
    search_filter_.clear();
    search_buf_[0] = '\0';
    populateVersionData();
    if (active_client_index_ != 0) {
        if (auto* cv = registry_->getVersion(active_client_index_))
            syncFromClient(*cv);
        else
            active_client_index_ = 0;
    }
    if (active_client_index_ == 0 && !filtered_versions_.empty()) {
        selectClient(filtered_versions_[0]);
    }
}

bool ClientConfigurationController::hasDirty() const {
    if (!registry_) return false;
    if (!pending_deleted_.empty()) return true;
    if (!pending_created_.empty()) return true;
    for (const auto& [num, _] : registry_->getVersionsMap())
        if (auto* cv = registry_->getVersion(num))
            if (cv->isDirty()) return true;
    return false;
}

bool ClientConfigurationController::validateBeforeSave() {
    std::unordered_set<std::string> names;
    for (const auto& [index, cv] : registry_->getVersionsMap()) {
        if (pending_deleted_.count(index)) continue;
        if (cv.getName().empty()) {
            validation_error_ = std::format("Client with index {} has an empty name.", index);
            return false;
        }
        if (!names.insert(cv.getName()).second) {
            validation_error_ = std::format("Duplicate client name: '{}'.", cv.getName());
            return false;
        }
    }
    return true;
}

// === Asset detection ===

void ClientConfigurationController::runAssetDetection() {
    if (active_client_index_ == 0 || !registry_) return;
    auto* cv = registry_->getVersion(active_client_index_);
    if (!cv) return;
    syncToClient(*cv);

    auto detailed = Services::ClientAssetDetector::detectDetailed(
        cv->getClientPath(), cv->getMetadataFile(), cv->getSpritesFile(),
        &registry_->getVersionsMap());

    applyDetailedDetectionResult(detailed);
    syncToClient(*cv);
    for (const auto& w : detailed.base.warnings)
        spdlog::warn("Asset detection: {}", w);
}

// === Filter / grouping ===

bool ClientConfigurationController::matchesFilter(const Domain::ClientVersion& ver) const {
    if (search_filter_.empty()) return true;
    std::string haystack = std::to_string(ver.getIndex()) + " " +
        toLower(ver.getName()) + " " + std::to_string(ver.getVersion()) + " " +
        toLower(ver.getDescription()) + " " +
        toLower(dataSourceToString(ver.getDataSource()));
    return haystack.find(search_filter_) != std::string::npos;
}

void ClientConfigurationController::populateVersionData() {
    filtered_versions_.clear();
    for (const auto& [index, cv] : registry_->getVersionsMap()) {
        if (pending_deleted_.count(index)) continue;
        if (!matchesFilter(cv)) continue;
        filtered_versions_.push_back(index);
    }
    std::sort(filtered_versions_.begin(), filtered_versions_.end());
}

void ClientConfigurationController::setSearchFilter(const std::string& filter) {
    search_filter_ = toLower(filter);
    populateVersionData();
}

// === Property state tracking ===

void ClientConfigurationController::setPropertyState(uint32_t index, const char* name,
                                                     Domain::PropertyVisualState state) {
    property_states_[index][name] = state;
}

Domain::PropertyVisualState
ClientConfigurationController::getPropertyState(uint32_t index, const char* name) const {
    auto it = property_states_.find(index);
    if (it == property_states_.end()) return Domain::PropertyVisualState::Default;
    auto pit = it->second.find(name);
    if (pit == it->second.end()) return Domain::PropertyVisualState::Default;
    return pit->second;
}

void ClientConfigurationController::clearPropertyStates(uint32_t index) {
    property_states_.erase(index);
}

void ClientConfigurationController::markAllPendingAsSaved(uint32_t index) {
    auto it = property_states_.find(index);
    if (it == property_states_.end()) return;
    for (auto& [name, state] : it->second)
        if (state == Domain::PropertyVisualState::Pending) state = Domain::PropertyVisualState::Saved;
}

const std::unordered_map<std::string, Domain::PropertyVisualState>&
ClientConfigurationController::getStates(uint32_t index) const {
    static const std::unordered_map<std::string, Domain::PropertyVisualState> kEmpty;
    auto it = property_states_.find(index);
    return it != property_states_.end() ? it->second : kEmpty;
}

// === Sync ===

} // namespace Presentation
} // namespace MapEditor
