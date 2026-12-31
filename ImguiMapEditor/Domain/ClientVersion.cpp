#include "ClientVersion.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <string_view>
#include <system_error>
#include <vector>

namespace MapEditor {
namespace Domain {

namespace {

bool isRegularFile(const std::filesystem::path &p) {
  std::error_code ec;
  return !p.empty() && std::filesystem::exists(p, ec) &&
         !std::filesystem::is_directory(p, ec);
}

bool isCatalogJsonPath(const std::filesystem::path &p) {
  if (p.empty()) return false;
  return Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(p.filename()),
                                      "catalog-content.json") ||
         Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(p.extension()),
                                      ".json");
}

bool isCatalogJsonSubpath(const std::string &file_or_path) {
  return !file_or_path.empty() &&
         isCatalogJsonPath(Utils::toUtf8Path(file_or_path));
}

bool isAppearancesDatFilename(const std::filesystem::path &p) {
  const std::string lower = Utils::toLowerAscii(Utils::fromUtf8Path(p.filename()));
  return (lower.starts_with("appearances-") || lower == "appearances.dat") &&
         lower.ends_with(".dat");
}

} // namespace

ClientVersion::ClientVersion(uint32_t index, uint32_t version, const std::string &name,
                             uint32_t otb_version)
    : index_(index), version_(version), name_(name), otb_version_(otb_version) {}

std::filesystem::path ClientVersion::resolveDataPath(
    const std::filesystem::path &data_root) const {
  if (data_directory_.empty()) return {};
  std::error_code ec;
  const std::filesystem::path dir_path = Utils::toUtf8Path(data_directory_);
  if (dir_path.is_absolute()) {
    return (std::filesystem::is_directory(dir_path, ec) && !ec)
               ? dir_path
               : std::filesystem::path{};
  }

  const std::filesystem::path base =
      data_root.empty() ? (std::filesystem::current_path(ec) / "data") : data_root;

  if (std::filesystem::exists(base / dir_path, ec) && !ec) {
    return base / dir_path;
  }
  ec.clear();
  if (dir_path.has_parent_path() && dir_path.parent_path().filename() == "data") {
    const auto stripped = base / dir_path.filename();
    if (std::filesystem::exists(stripped, ec) && !ec) return stripped;
    ec.clear();
  }
  if (data_source_ == ItemDataSource::Protobuf) {
    if (std::filesystem::is_directory(base / "1525-CrystalServer", ec) && !ec) {
      return base / "1525-CrystalServer";
    }
    ec.clear();
    if (std::filesystem::is_directory(base / "1330", ec) && !ec) {
      return base / "1330";
    }
  }
  return {};
}

std::filesystem::path ClientVersion::getItemMetadataPath(
    std::optional<ItemDataSource> source_override,
    const std::filesystem::path &data_root) const {
  const ItemDataSource effective_source = source_override.value_or(data_source_);
  if (effective_source == ItemDataSource::DAT ||
      effective_source == ItemDataSource::Protobuf) {
    return {};
  }

  // 1. User-provided path from preferences (explicit override - fail closed)
  if (!custom_items_db_path_.empty()) {
    std::filesystem::path custom = custom_items_db_path_;
    if (custom.is_relative() && !client_path_.empty()) {
      custom = client_path_ / custom;
    }
    if (!source_override.has_value() || *source_override == data_source_) {
      return custom;
    }
    const std::string ext =
        Utils::toLowerAscii(Utils::fromUtf8Path(custom.extension()));
    const bool wants_srv = (effective_source == ItemDataSource::SRV);
    if ((wants_srv && ext == ".srv") || (!wants_srv && ext == ".otb")) {
      return custom;
    }
    const auto sibling = custom.parent_path() / (wants_srv ? "items.srv" : "items.otb");
    if (isRegularFile(sibling)) return sibling;
  }

  const char *expected_name =
      (effective_source == ItemDataSource::SRV) ? "items.srv" : "items.otb";

  // 2. Bundled version data directory: <data_root>/[dataDirectory]/{,items/}items.{otb,srv}
  const auto data_dir = resolveDataPath(data_root);
  if (!data_dir.empty()) {
    if (auto found = Utils::findFileInDirIgnoreCase(data_dir, expected_name);
        !found.empty()) {
      return found;
    }
    if (auto found =
            Utils::findFileInDirIgnoreCase(data_dir / "items", expected_name);
        !found.empty()) {
      return found;
    }
  }

  // 3. Client directory fallback when bundled version data lacks the database
  if (!client_path_.empty()) {
    if (auto found = Utils::findFileInDirIgnoreCase(client_path_, expected_name);
        !found.empty()) {
      return found;
    }
    if (auto found = Utils::findFileInDirIgnoreCase(client_path_ / "items",
                                                    expected_name);
        !found.empty()) {
      return found;
    }
  }

  return {};
}

std::filesystem::path ClientVersion::resolveClientSubpath(
    const std::string &file_or_path) const {
  if (file_or_path.empty()) return {};
  std::filesystem::path p = Utils::toUtf8Path(file_or_path);
  return (p.is_absolute() || client_path_.empty()) ? p : (client_path_ / p);
}

std::filesystem::path ClientVersion::getDatPath() const {
  return resolveClientSubpath(metadata_file_);
}

std::filesystem::path ClientVersion::getSprPath() const {
  return resolveClientSubpath(sprites_file_);
}

std::filesystem::path ClientVersion::getResolvedDatPath() const {
  if (!metadata_file_.empty()) {
    const auto configured = getDatPath();
    if (isRegularFile(configured)) return configured;
    return Utils::findFileInDirIgnoreCase(
        configured.parent_path(), Utils::fromUtf8Path(configured.filename()));
  }
  return Utils::findFileInDirIgnoreCase(client_path_, "Tibia.dat");
}

std::filesystem::path ClientVersion::getResolvedSprPath() const {
  if (!sprites_file_.empty()) {
    const auto configured = getSprPath();
    if (isRegularFile(configured)) return configured;
    return Utils::findFileInDirIgnoreCase(
        configured.parent_path(), Utils::fromUtf8Path(configured.filename()));
  }
  return Utils::findFileInDirIgnoreCase(client_path_, "Tibia.spr");
}

std::filesystem::path ClientVersion::getCatalogPath() const {
  if (isCatalogJsonSubpath(sprites_file_)) return resolveClientSubpath(sprites_file_);
  if (isCatalogJsonSubpath(metadata_file_)) return resolveClientSubpath(metadata_file_);
  if (!metadata_file_.empty()) {
    const auto dat = getDatPath();
    if (!dat.empty()) {
      const auto sibling = dat.parent_path() / "catalog-content.json";
      if (isRegularFile(sibling)) return sibling;
    }
  }
  if (!client_path_.empty()) {
    if (isRegularFile(client_path_ / "assets" / "catalog-content.json")) {
      return client_path_ / "assets" / "catalog-content.json";
    }
    if (isRegularFile(client_path_ / "catalog-content.json")) {
      return client_path_ / "catalog-content.json";
    }
  }
  return {};
}

std::filesystem::path ClientVersion::getAppearancesPath() const {
  const auto catalog = getCatalogPath();
  if (!isRegularFile(catalog)) return {};

  // Filesystem-only resolution (authoritative JSON resolution lives in IO::CatalogContentCodec)
  if (!metadata_file_.empty()) {
    const auto meta = getDatPath();
    if (!meta.empty() &&
        Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(meta.extension()),
                                     ".dat") &&
        isRegularFile(meta)) {
      return meta;
    }
  }

  std::error_code ec;
  const auto dir = catalog.parent_path();
  if (dir.empty() || !std::filesystem::exists(dir, ec)) return {};
  std::vector<std::filesystem::path> matches;
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    std::error_code entry_ec;
    if (entry.is_regular_file(entry_ec) && !entry_ec &&
        isAppearancesDatFilename(entry.path())) {
      matches.push_back(entry.path().lexically_normal());
    }
  }
  if (matches.empty()) return {};
  std::sort(matches.begin(), matches.end());
  return matches.front();
}

bool ClientVersion::isConfigured() const {
  if (!client_path_.empty()) return true;
  if (data_source_ == ItemDataSource::Protobuf) {
    const auto catalog = getCatalogPath();
    return !catalog.empty() && catalog.is_absolute() && isRegularFile(catalog);
  }
  const auto dat = getDatPath();
  const auto spr = getSprPath();
  return !dat.empty() && dat.is_absolute() && isRegularFile(dat) &&
         !spr.empty() && spr.is_absolute() && isRegularFile(spr);
}

bool ClientVersion::hasValidPaths() const {
  if (data_source_ == ItemDataSource::Protobuf) {
    const auto catalog = getCatalogPath();
    return !catalog.empty() && isRegularFile(catalog);
  }
  return !getResolvedDatPath().empty();
}

std::filesystem::path ClientVersion::getResolvedCustomItemsXmlPath() const {
  if (custom_items_xml_path_.empty()) {
    return {};
  }
  if (custom_items_xml_path_.is_relative() && !client_path_.empty()) {
    return (client_path_ / custom_items_xml_path_).lexically_normal();
  }
  return custom_items_xml_path_.lexically_normal();
}

bool ClientVersion::validateFiles(const std::filesystem::path &data_root) const {
  if (!custom_items_xml_path_.empty()) {
    if (!isRegularFile(getResolvedCustomItemsXmlPath())) {
      return false;
    }
  }

  if (data_source_ == ItemDataSource::Protobuf) {
    const auto catalog = getCatalogPath();
    if (catalog.empty() || !isCatalogJsonPath(catalog) ||
        !isRegularFile(catalog)) {
      return false;
    }
    if (!sprites_file_.empty() && !isRegularFile(getSprPath())) {
      return false;
    }
    return !getAppearancesPath().empty();
  }

  if (getResolvedDatPath().empty() || getResolvedSprPath().empty()) {
    return false;
  }

  switch (data_source_) {
  case ItemDataSource::OTB:
  case ItemDataSource::SRV: {
    const auto path = getItemMetadataPath(std::nullopt, data_root);
    if (isRegularFile(path)) return true;
    if (!custom_items_db_path_.empty()) return false;
    std::error_code ec;
    const std::filesystem::path base =
        data_root.empty() ? (std::filesystem::current_path(ec) / "data") : data_root;
    const std::filesystem::path filename =
        path.empty()
            ? std::filesystem::path(
                  (data_source_ == ItemDataSource::SRV) ? "items.srv" : "items.otb")
            : path.filename();
    return !Utils::findFileInDirIgnoreCase(base, Utils::fromUtf8Path(filename))
                .empty();
  }
  case ItemDataSource::DAT:
    return true;
  default:
    return false;
  }
}

} // namespace Domain
} // namespace MapEditor
