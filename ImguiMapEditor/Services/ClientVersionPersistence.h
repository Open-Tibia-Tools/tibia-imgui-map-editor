#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Services {

class ClientVersionPersistence {
public:
  static std::pair<std::map<uint32_t, Domain::ClientVersion>, uint32_t>
  loadFromToml(const std::filesystem::path &path);

  static bool saveToToml(
      const std::filesystem::path &path,
      const std::map<uint32_t, Domain::ClientVersion> &versions,
      uint32_t default_index,
      std::string *out_error = nullptr);

  static std::vector<Domain::ClientTemplate> loadTemplatesFromToml(
      const std::filesystem::path &path);

  static bool exportProfileToToml(
      const std::filesystem::path &path,
      const Domain::ClientVersion &profile,
      bool strip_local_paths,
      std::string *out_error = nullptr);

  static std::optional<Domain::ClientVersion> importProfileFromToml(
      const std::filesystem::path &path,
      std::string *out_error = nullptr);
};

} // namespace Services
} // namespace MapEditor
