#include "ClientVersionRegistry.h"
#include "ClientVersionPersistence.h"
#include "StoragePaths.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <tuple>
#include <vector>

namespace MapEditor {
namespace Services {

namespace {

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
}

bool isDirectory(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::is_directory(p, ec) && !ec;
}

std::filesystem::path resolveDirInRoot(const std::filesystem::path &data_root,
                                       std::string_view dir_name) {
  if (dir_name.empty()) {
    return {};
  }
  if (!data_root.empty()) {
    const std::filesystem::path rel = Utils::toUtf8Path(dir_name);
    if (rel.is_absolute() && isDirectory(rel)) {
      return rel;
    }
    const auto cand = data_root / rel;
    if (isDirectory(cand)) {
      return cand;
    }
    return {};
  }
  return StoragePaths::resolveVersionDataDir(dir_name);
}

bool hasPackMaterials(const std::filesystem::path &data_root,
                      std::string_view dir_name) {
  const auto dir = resolveDirInRoot(data_root, dir_name);
  return !dir.empty() && isRegularFile(dir / "materials.xml");
}

} // namespace

bool ClientVersionRegistry::migrateDataDirectories(
    const std::filesystem::path &data_root) {
  const auto findTemplateDataDir =
      [this](uint32_t version, Domain::ItemDataSource src) -> std::string {
    for (const auto &tpl : templates_) {
      if (tpl.version == version && tpl.data_source == src &&
          !tpl.data_directory.empty()) {
        return tpl.data_directory;
      }
    }
    if (src == Domain::ItemDataSource::Protobuf) {
      const Domain::ClientTemplate *latest = nullptr;
      for (const auto &tpl : templates_) {
        if (tpl.data_source == Domain::ItemDataSource::Protobuf &&
            !tpl.data_directory.empty() &&
            (!latest || tpl.version >= latest->version)) {
          latest = &tpl;
        }
      }
      if (latest) {
        return latest->data_directory;
      }
    }
    return {};
  };

  const bool has_crystal_pack = hasPackMaterials(data_root, "1525-CrystalServer");
  const bool has_1330_pack = !resolveDirInRoot(data_root, "1330").empty();
  bool migrated_any = false;

  for (auto &[index, cv] : versions_) {
    (void)index;
    const std::string current = cv.getDataDirectory();

    if (cv.getDataSource() == Domain::ItemDataSource::Protobuf &&
        cv.getVersion() >= 1330u) {
      const bool is_stale_proto_dir =
          current.empty() ||
          Utils::equalsIgnoreCaseAscii(current, "1330") ||
          Utils::equalsIgnoreCaseAscii(current, "1525");
      if (!is_stale_proto_dir) {
        continue;
      }

      std::string target;
      if (has_crystal_pack) {
        target = "1525-CrystalServer";
      } else {
        const std::string tpl_dir =
            findTemplateDataDir(cv.getVersion(), cv.getDataSource());
        if (!tpl_dir.empty() && !resolveDirInRoot(data_root, tpl_dir).empty()) {
          target = tpl_dir;
        } else if (has_1330_pack) {
          target = "1330";
        }
      }

      if (!target.empty() && target != current) {
        cv.setDataDirectory(target);
        migrated_any = true;
        spdlog::info(
            "Migrated Protobuf client '{}' (v{}) dataDirectory '{}' -> '{}'",
            cv.getName(), cv.getVersion(), current, target);
      }
      continue;
    }

    if (current.empty() && cv.getVersion() != 0u) {
      std::string target =
          findTemplateDataDir(cv.getVersion(), cv.getDataSource());
      if (target.empty() || resolveDirInRoot(data_root, target).empty()) {
        const std::string ver_str = std::to_string(cv.getVersion());
        if (!resolveDirInRoot(data_root, ver_str).empty()) {
          target = ver_str;
        } else {
          target.clear();
        }
      }
      if (!target.empty()) {
        cv.setDataDirectory(target);
        migrated_any = true;
        spdlog::info("Auto-detected data directory for '{}': {}",
                     cv.getName(), cv.getDataDirectory());
      }
    }
  }

  return migrated_any;
}

bool ClientVersionRegistry::loadDefaults(const ConfigService &config) {
  (void)config;
  std::error_code ec;

  // 1. Load built-in templates from bundled clients_templates.toml
  const auto templates_path = StoragePaths::findBundledTemplatesToml();
  if (!templates_path.empty() && std::filesystem::exists(templates_path, ec) && !ec) {
    templates_ = ClientVersionPersistence::loadTemplatesFromToml(templates_path);
    spdlog::info("Loaded {} client templates from: {}",
                 templates_.size(), Utils::fromUtf8Path(templates_path));
  } else {
    spdlog::warn("Bundled clients_templates.toml not found");
  }

  // 2. Resolve saved clients file (respects pre-set clients_file_path_ for tests)
  if (clients_file_path_.empty()) {
    clients_file_path_ = StoragePaths::getClientsSavedTomlPath();
  }

  ec.clear();
  if (!clients_file_path_.empty() &&
      std::filesystem::exists(clients_file_path_, ec) && !ec) {
    auto [loaded_versions, loaded_default] =
        ClientVersionPersistence::loadFromToml(clients_file_path_);
    versions_ = std::move(loaded_versions);
    default_index_ = loaded_default;

    if (!versions_.empty()) {
      setNextIndex(versions_.rbegin()->first);
    }
    if (default_index_ != 0 && versions_.find(default_index_) != versions_.end()) {
      setDefaultVersion(default_index_);
    } else {
      setDefaultVersion(0);
    }
    spdlog::info("Loaded {} saved clients from: {}",
                 versions_.size(), Utils::fromUtf8Path(clients_file_path_));

    // Heal missing or stale Protobuf/saved data directories and persist once
    if (migrateDataDirectories()) {
      if (!ClientVersionPersistence::saveToToml(clients_file_path_, versions_,
                                                default_index_)) {
        spdlog::warn("Failed to persist migrated client data directories to '{}'",
                     Utils::fromUtf8Path(clients_file_path_));
      }
    }

    return true;
  }

  // No saved clients yet - fresh install, user will add them
  spdlog::info("No saved clients found at {} - starting with empty list",
               Utils::fromUtf8Path(clients_file_path_));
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
  const auto data_root = StoragePaths::getBundledDataDir();
  const Domain::ClientVersion *best = nullptr;
  auto score = [&data_root](const Domain::ClientVersion &cv) {
    return std::tuple<bool, bool, bool>(cv.validateFiles(data_root), cv.hasValidPaths(), cv.isDefault());
  };
  for (const auto &[index, cv] : versions_) {
    (void)index;
    if (cv.getOtbVersion() == otb_minor && cv.getOtbMajor() == items_major) {
      if (!best || score(cv) > score(*best)) {
        best = &cv;
      }
    }
  }
  if (!best && items_major == 3u && otb_minor == 3u) {
    // TFS 1.5 Downgrades 8.0 ships world.otbm with items=3.3 while client 8.00
    // uses OTB 2.7; fall back to an installed 8.00 OTB profile when exact 3.3
    // does not exist.
    for (const auto &[index, cv] : versions_) {
      (void)index;
      if (cv.getVersion() == 800u &&
          cv.getDataSource() == Domain::ItemDataSource::OTB) {
        if (!best || score(cv) > score(*best)) {
          best = &cv;
        }
      }
    }
  }
  return best;
}

const Domain::ClientVersion *
ClientVersionRegistry::findBestByVersion(uint32_t version) const {
  const auto data_root = StoragePaths::getBundledDataDir();
  const Domain::ClientVersion *best = nullptr;
  auto score = [&data_root](const Domain::ClientVersion &cv) {
    return std::tuple<bool, bool, bool>(cv.validateFiles(data_root), cv.hasValidPaths(), cv.isDefault());
  };
  for (const auto &[index, cv] : versions_) {
    (void)index;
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
    (void)idx;
    result.push_back(&version);
  }

  std::sort(result.begin(), result.end(), [](const auto *a, const auto *b) {
    return a->getIndex() < b->getIndex();
  });

  return result;
}

bool ClientVersionRegistry::hasAnyValidPaths() const {
  const auto data_root = StoragePaths::getBundledDataDir();
  for (const auto &[num, version] : versions_) {
    (void)num;
    if (version.validateFiles(data_root)) {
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
