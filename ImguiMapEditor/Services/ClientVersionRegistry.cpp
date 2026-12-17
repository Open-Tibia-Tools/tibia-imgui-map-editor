#include "ClientVersionRegistry.h"
#include "ClientVersionPersistence.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Services {

bool ClientVersionRegistry::loadDefaults(const ConfigService &config) {
  // 1. Load templates from client_templates.json
  std::vector<std::filesystem::path> template_paths = {
      "data/clients_templates.json", "../data/clients_templates.json", "clients_templates.json"};

  for (const auto &path : template_paths) {
    if (std::filesystem::exists(path)) {
      auto templates = ClientVersionPersistence::loadTemplatesFromJson(path);
      templates_ = std::move(templates);
      spdlog::info("Loaded {} client templates from: {}", templates_.size(), path.string());
      break;
    }
  }

  // 2. Load saved clients from clients_saved.json (if missing, empty list — no error)
  std::vector<std::filesystem::path> saved_paths = {
      "data/clients_saved.json", "../data/clients_saved.json", "clients_saved.json"};

  for (const auto &path : saved_paths) {
    if (std::filesystem::exists(path)) {
      auto data = ClientVersionPersistence::loadFromJson(path);
      versions_ = std::move(data.first);
      default_index_ = data.second;
      clients_json_path_ = path;
      if (!versions_.empty()) {
          setNextIndex(versions_.rbegin()->first);
      }
      if (default_index_ != 0 && versions_.find(default_index_) != versions_.end()) {
          setDefaultVersion(default_index_);
      } else {
          setDefaultVersion(0);
      }
      spdlog::info("Loaded {} saved clients from: {}", versions_.size(), path.string());

      // Auto-detect data directories for versions without one set
      for (auto &[index, cv] : versions_) {
        if (cv.getDataDirectory().empty()) {
          cv.autoDetectDataDirectory();
          if (!cv.getDataDirectory().empty()) {
            spdlog::info("Auto-detected data directory for '{}': {}",
                         cv.getName(), cv.getDataDirectory());
          }
        }
      }

      return true;
    }
  }

  // No saved clients yet — that's fine, user will add them
  spdlog::info("No saved clients found — starting with empty list");
  return true;
}

Domain::ClientVersion *
ClientVersionRegistry::getVersion(uint32_t index) {
  auto it = versions_.find(index);
  return it != versions_.end() ? &it->second : nullptr;
}

const Domain::ClientVersion *
ClientVersionRegistry::getVersion(uint32_t index) const {
  auto it = versions_.find(index);
  return it != versions_.end() ? &it->second : nullptr;
}

const Domain::ClientVersion *
ClientVersionRegistry::findBestMatch(uint32_t otb_minor, uint32_t items_major) const {
  const Domain::ClientVersion *best = nullptr;
  auto score = [](const Domain::ClientVersion &cv) {
    return std::tuple<bool, bool, bool>(cv.validateFiles(), cv.hasValidPaths(), cv.isDefault());
  };
  for (const auto &[index, cv] : versions_) {
    if (cv.getOtbVersion() == otb_minor && cv.getOtbMajor() == items_major) {
      if (!best || score(cv) > score(*best)) {
        best = &cv;
      }
    }
  }
  return best;
}

const Domain::ClientVersion *
ClientVersionRegistry::findBestByVersion(uint32_t version) const {
  const Domain::ClientVersion *best = nullptr;
  auto score = [](const Domain::ClientVersion &cv) {
    return std::tuple<bool, bool, bool>(cv.validateFiles(), cv.hasValidPaths(), cv.isDefault());
  };
  for (const auto &[index, cv] : versions_) {
    if (cv.getVersion() == version) {
      if (!best || score(cv) > score(*best)) {
        best = &cv;
      }
    }
  }
  return best;
}

std::vector<const Domain::ClientVersion *>
ClientVersionRegistry::getAllVersions() const {
  std::vector<const Domain::ClientVersion *> result;
  result.reserve(versions_.size());

  for (const auto &[idx, version] : versions_) {
    result.push_back(&version);
  }

  std::sort(result.begin(), result.end(), [](const auto *a, const auto *b) {
    return a->getIndex() < b->getIndex();
  });

  return result;
}

bool ClientVersionRegistry::hasAnyValidPaths() const {
  for (const auto &[num, version] : versions_) {
    if (version.validateFiles()) {
      return true;
    }
  }
  return false;
}

void ClientVersionRegistry::setDefaultVersion(uint32_t index) {
  for (auto &[num, version] : versions_) {
    version.setDefault(false);
  }

  if (index != 0) {
    if (auto *version = getVersion(index)) {
      version->setDefault(true);
      default_index_ = index;
      return;
    }
  }
  default_index_ = 0;
}

bool ClientVersionRegistry::addClient(const Domain::ClientVersion &version) {
  uint32_t idx = version.getIndex();
  if (versions_.find(idx) != versions_.end()) {
    spdlog::warn("Cannot add client index {}: already exists", idx);
    return false;
  }
  versions_[idx] = version;
  if (version.isDefault()) {
    setDefaultVersion(idx);
  } else if (default_index_ == idx) {
    default_index_ = 0;
  }
  spdlog::info("Added client index {}", idx);
  return true;
}

bool ClientVersionRegistry::updateClient(uint32_t index,
                                         const Domain::ClientVersion &updated) {
  auto it = versions_.find(index);
  if (it == versions_.end()) {
    spdlog::warn("Cannot update client with index {}: not found", index);
    return false;
  }

  it->second = updated;
  it->second.setIndex(index);

  if (updated.isDefault()) {
    setDefaultVersion(index);
  } else if (default_index_ == index) {
    it->second.setDefault(false);
    default_index_ = 0;
  }

  spdlog::info("Updated client with index {}", index);
  return true;
}

bool ClientVersionRegistry::removeClient(uint32_t index) {
  auto it = versions_.find(index);
  if (it == versions_.end()) {
    spdlog::warn("Cannot remove client with index {}: not found", index);
    return false;
  }

  if (default_index_ == index) {
    default_index_ = 0;
  }

  versions_.erase(it);
  spdlog::info("Removed client with index {}", index);
  return true;
}

void ClientVersionRegistry::backupVersion(uint32_t index) {
  auto it = versions_.find(index);
  if (it != versions_.end()) {
    it->second.backup();
  }
}

void ClientVersionRegistry::restoreVersion(uint32_t index) {
  auto it = versions_.find(index);
  if (it != versions_.end()) {
    it->second.restore();
    it->second.clearDirty();
  }
}

} // namespace Services
} // namespace MapEditor
