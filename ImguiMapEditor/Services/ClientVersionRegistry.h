#pragma once
#include "Domain/ClientVersion.h"
#include "Services/StoragePaths.h"
#include <filesystem>
#include <map>
#include <memory>
#include <vector>

namespace MapEditor {
namespace Services {

class ConfigService;

class ClientVersionRegistry {
public:
  ClientVersionRegistry() noexcept = default;
  explicit ClientVersionRegistry(StoragePaths storage_paths) noexcept
      : storage_paths_(storage_paths) {}
  ~ClientVersionRegistry() = default;

  [[nodiscard]] const StoragePaths &getStoragePaths() const noexcept {
    return storage_paths_;
  }

  bool loadDefaults(const ConfigService &config);

  /**
   * Heal missing or stale Protobuf/saved data directories against `data_root`
   * (defaults to the injected StoragePaths::getBundledDataDir() when empty).
   * @return true if any profile's dataDirectory was updated.
   */
  bool migrateDataDirectories(const std::filesystem::path &data_root = {});

  Domain::ClientVersion *getVersion(uint32_t index);
  const Domain::ClientVersion *getVersion(uint32_t index) const;

  const Domain::ClientVersion *findBestMatch(uint32_t otb_minor, uint32_t items_major) const;
  const Domain::ClientVersion *findBestByVersion(uint32_t version) const;

  std::vector<const Domain::ClientVersion *> getAllVersions() const;

  void setDefaultVersion(uint32_t index);
  uint32_t getDefaultVersion() const { return default_index_; }
  const Domain::ClientVersion *getDefaultClient() const {
    return default_index_ != 0 ? getVersion(default_index_) : nullptr;
  }

  void setNextIndex(uint32_t index) { if (index >= next_index_) next_index_ = index; }

  const std::vector<Domain::ClientTemplate> &getTemplates() const { return templates_; }

  const std::map<uint32_t, Domain::ClientVersion> &getVersionsMap() const {
    return versions_;
  }

  bool isEmpty() const { return versions_.empty(); }

  bool addClient(const Domain::ClientVersion &version);
  bool updateClient(uint32_t index, const Domain::ClientVersion &updated);
  bool removeClient(uint32_t index);

  const std::filesystem::path &getClientsFilePath() const { return clients_file_path_; }
  void setClientsFilePath(const std::filesystem::path &p) { clients_file_path_ = p; }

private:
  StoragePaths storage_paths_;
  std::map<uint32_t, Domain::ClientVersion> versions_;
  uint32_t default_index_ = 0;
  uint32_t next_index_ = 0;
  std::filesystem::path clients_file_path_;
  std::vector<Domain::ClientTemplate> templates_;
};

} // namespace Services
} // namespace MapEditor
