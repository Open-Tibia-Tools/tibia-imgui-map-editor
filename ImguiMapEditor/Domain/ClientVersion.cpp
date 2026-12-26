#include "ClientVersion.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <fstream>
#include <string_view>
#include <system_error>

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

bool isSafeRelativeSubpath(const std::string &rel) {
  if (rel.empty()) return false;
  const std::filesystem::path p = Utils::toUtf8Path(rel);
  if (p.is_absolute()) return false;
  for (const auto &part : p) {
    if (part == "..") return false;
  }
  return true;
}

bool readJsonString(std::string_view text, size_t &pos, std::string &out) {
  if (pos >= text.size() || text[pos] != '"') return false;
  ++pos;
  out.clear();
  while (pos < text.size()) {
    const char ch = text[pos++];
    if (ch == '\\' && pos < text.size()) {
      const char esc = text[pos++];
      switch (esc) {
      case '"':  out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case '/':  out.push_back('/'); break;
      case 'n':  out.push_back('\n'); break;
      case 'r':  out.push_back('\r'); break;
      case 't':  out.push_back('\t'); break;
      default:   out.push_back(esc); break;
      }
      continue;
    }
    if (ch == '"') return true;
    out.push_back(ch);
  }
  return false;
}

void skipJsonWhitespace(std::string_view text, size_t &pos) {
  while (pos < text.size() && Utils::isAsciiSpace(text[pos])) {
    ++pos;
  }
}

void skipJsonValue(std::string_view text, size_t &pos) {
  skipJsonWhitespace(text, pos);
  if (pos >= text.size()) return;
  if (text[pos] == '"') {
    std::string ignored;
    readJsonString(text, pos, ignored);
    return;
  }
  if (text[pos] == '{' || text[pos] == '[') {
    const char open_ch = text[pos];
    const char close_ch = (open_ch == '{') ? '}' : ']';
    int depth = 0;
    while (pos < text.size()) {
      if (text[pos] == '"') {
        std::string ignored;
        readJsonString(text, pos, ignored);
        continue;
      }
      if (text[pos] == open_ch) {
        ++depth;
      } else if (text[pos] == close_ch) {
        ++pos;
        if (--depth <= 0) return;
        continue;
      }
      ++pos;
    }
    return;
  }
  while (pos < text.size() && text[pos] != ',' && text[pos] != '}' &&
         text[pos] != ']') {
    ++pos;
  }
}

// Lightweight std-only extractor for the "appearances" entry's "file" field in
// Tibia's catalog-content.json (keeps Domain/ free of IO/ and external JSON deps).
std::optional<std::string> extractAppearancesFilenameFromCatalog(
    const std::filesystem::path &catalog_path) {
  constexpr size_t kMaxCatalogBytes = 4u * 1024u * 1024u;
  std::ifstream file(catalog_path, std::ios::binary);
  if (!file.is_open()) return std::nullopt;

  file.seekg(0, std::ios::end);
  const auto end_pos = file.tellg();
  if (end_pos <= 0 || static_cast<size_t>(end_pos) > kMaxCatalogBytes) {
    return std::nullopt;
  }
  file.seekg(0, std::ios::beg);

  std::string content(static_cast<size_t>(end_pos), '\0');
  if (!file.read(content.data(), static_cast<std::streamsize>(content.size()))) {
    return std::nullopt;
  }

  const std::string_view sv(content);
  size_t pos = 0;
  while (pos < sv.size()) {
    if (sv[pos] == '"') {
      std::string ignored;
      readJsonString(sv, pos, ignored);
      continue;
    }
    if (sv[pos] != '{') {
      ++pos;
      continue;
    }

    ++pos; // consume '{'
    std::string entry_type;
    std::string entry_file;
    while (pos < sv.size()) {
      skipJsonWhitespace(sv, pos);
      if (pos >= sv.size() || sv[pos] == '}') {
        if (pos < sv.size()) ++pos;
        break;
      }
      if (sv[pos] == ',') {
        ++pos;
        continue;
      }
      std::string key;
      if (!readJsonString(sv, pos, key)) break;
      skipJsonWhitespace(sv, pos);
      if (pos >= sv.size() || sv[pos] != ':') break;
      ++pos;
      skipJsonWhitespace(sv, pos);
      if (pos < sv.size() && sv[pos] == '"') {
        std::string val;
        if (readJsonString(sv, pos, val)) {
          if (Utils::equalsIgnoreCaseAscii(key, "type")) entry_type = std::move(val);
          else if (Utils::equalsIgnoreCaseAscii(key, "file")) entry_file = std::move(val);
        }
      } else {
        skipJsonValue(sv, pos);
      }
    }

    if (Utils::equalsIgnoreCaseAscii(entry_type, "appearances") &&
        isSafeRelativeSubpath(entry_file)) {
      return entry_file;
    }
  }
  return std::nullopt;
}

} // namespace

ClientVersion::ClientVersion(uint32_t index, uint32_t version, const std::string &name,
                             uint32_t otb_version)
    : index_(index), version_(version), name_(name), otb_version_(otb_version) {}

std::filesystem::path ClientVersion::resolveDataPath(
    const std::filesystem::path &data_root) const {
  if (data_directory_.empty()) return {};
  std::error_code ec;
  const std::filesystem::path base =
      data_root.empty() ? (std::filesystem::current_path(ec) / "data") : data_root;

  const std::filesystem::path dir_path = Utils::toUtf8Path(data_directory_);
  if (std::filesystem::exists(base / dir_path, ec) && !ec) {
    return base / dir_path;
  }
  ec.clear();
  if (dir_path.has_parent_path() && dir_path.parent_path().filename() == "data") {
    const auto stripped = base / dir_path.filename();
    if (std::filesystem::exists(stripped, ec) && !ec) return stripped;
    ec.clear();
  }
  if (dir_path.is_absolute() && std::filesystem::exists(dir_path, ec) && !ec) {
    return dir_path;
  }
  ec.clear();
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

void ClientVersion::autoDetectDataDirectory(const std::filesystem::path &data_root) {
  if (version_ == 0) return;
  std::error_code ec;
  const std::filesystem::path base =
      data_root.empty() ? (std::filesystem::current_path(ec) / "data") : data_root;

  if (data_source_ == ItemDataSource::Protobuf && version_ >= 1330u) {
    if (std::filesystem::is_directory(base / "1525-CrystalServer", ec) && !ec) {
      data_directory_ = "1525-CrystalServer";
      return;
    }
    ec.clear();
  }

  const std::string ver_str = std::to_string(version_);
  if (std::filesystem::is_directory(base / ver_str, ec) && !ec) {
    data_directory_ = ver_str;
    return;
  }
  ec.clear();

  if (data_source_ == ItemDataSource::Protobuf) {
    const std::string prefix = ver_str + "-";
    if (std::filesystem::is_directory(base, ec) && !ec) {
      for (const auto &entry : std::filesystem::directory_iterator(base, ec)) {
        if (entry.is_directory(ec)) {
          const std::string name = Utils::fromUtf8Path(entry.path().filename());
          if (Utils::startsWithInsensitive(name, prefix)) {
            data_directory_ = name;
            return;
          }
        }
      }
    }
    ec.clear();
    if (std::filesystem::is_directory(base / "1525-CrystalServer", ec) && !ec) {
      data_directory_ = "1525-CrystalServer";
      return;
    }
    ec.clear();
    if (std::filesystem::is_directory(base / "1330", ec) && !ec) {
      data_directory_ = "1330";
    }
  }
}

std::filesystem::path ClientVersion::getItemMetadataPath(
    std::optional<ItemDataSource> source_override,
    const std::filesystem::path &data_root) const {
  const ItemDataSource effective_source = source_override.value_or(data_source_);
  if (effective_source == ItemDataSource::DAT ||
      effective_source == ItemDataSource::Protobuf) {
    return {};
  }

  // 1. User-provided path from preferences (explicit override)
  if (!custom_items_db_path_.empty()) {
    std::filesystem::path custom = custom_items_db_path_;
    if (custom.is_relative() && !client_path_.empty() &&
        isRegularFile(client_path_ / custom)) {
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

  // 2. Bundled version data directory: <data_root>/[dataDirectory]/items.{otb,srv}
  const auto data_dir = resolveDataPath(data_root);
  if (!data_dir.empty() && isRegularFile(data_dir / expected_name)) {
    return data_dir / expected_name;
  }

  // 3. Client directory fallback when bundled version data lacks the database
  if (!client_path_.empty() && isRegularFile(client_path_ / expected_name)) {
    return client_path_ / expected_name;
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
  const auto configured = getDatPath();
  if (isRegularFile(configured)) return configured;
  if (!client_path_.empty()) {
    if (isRegularFile(client_path_ / "Tibia.dat")) return client_path_ / "Tibia.dat";
    if (isRegularFile(client_path_ / "tibia.dat")) return client_path_ / "tibia.dat";
  }
  return {};
}

std::filesystem::path ClientVersion::getResolvedSprPath() const {
  const auto configured = getSprPath();
  if (isRegularFile(configured)) return configured;
  if (!client_path_.empty()) {
    if (isRegularFile(client_path_ / "Tibia.spr")) return client_path_ / "Tibia.spr";
    if (isRegularFile(client_path_ / "tibia.spr")) return client_path_ / "tibia.spr";
  }
  return {};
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

  // Freshly resolve hashed appearances-*.dat referenced by catalog-content.json
  if (const auto app_file = extractAppearancesFilenameFromCatalog(catalog)) {
    if (isRegularFile(catalog.parent_path() / *app_file)) {
      return catalog.parent_path() / *app_file;
    }
    if (!client_path_.empty()) {
      if (isRegularFile(client_path_ / *app_file)) return client_path_ / *app_file;
      if (isRegularFile(client_path_ / "assets" / *app_file)) {
        return client_path_ / "assets" / *app_file;
      }
    }
    return {};
  }

  // Fallback when catalog-content.json does not declare an appearances entry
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
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.is_regular_file(ec) && isAppearancesDatFilename(entry.path())) {
      return entry.path();
    }
  }
  return {};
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

bool ClientVersion::validateFiles(const std::filesystem::path &data_root) const {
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
    std::error_code ec;
    const std::filesystem::path base =
        data_root.empty() ? (std::filesystem::current_path(ec) / "data") : data_root;
    const std::filesystem::path filename =
        path.empty()
            ? std::filesystem::path(
                  (data_source_ == ItemDataSource::SRV) ? "items.srv" : "items.otb")
            : path.filename();
    return isRegularFile(base / filename);
  }
  case ItemDataSource::DAT:
    return true;
  default:
    return false;
  }
}

void ClientVersion::backup() {
  backup_data_ = BackupData{
      version_, name_, otb_version_, otb_major_, map_versions_supported_,
      dat_signature_, spr_signature_, client_path_, data_directory_, description_,
      metadata_file_, sprites_file_, data_source_, is_default_, transparency_,
      extended_override_, frame_durations_override_, frame_groups_override_,
      dat_format_, custom_items_db_path_, custom_items_xml_path_,
  };
}

void ClientVersion::restore() {
  version_ = backup_data_.version;
  name_ = backup_data_.name;
  otb_version_ = backup_data_.otb_version;
  otb_major_ = backup_data_.otb_major;
  map_versions_supported_ = backup_data_.map_versions_supported;
  dat_signature_ = backup_data_.dat_signature;
  spr_signature_ = backup_data_.spr_signature;
  client_path_ = backup_data_.client_path;
  data_directory_ = backup_data_.data_directory;
  description_ = backup_data_.description;
  metadata_file_ = backup_data_.metadata_file;
  sprites_file_ = backup_data_.sprites_file;
  data_source_ = backup_data_.data_source;
  is_default_ = backup_data_.is_default;
  transparency_ = backup_data_.transparency;
  extended_override_ = backup_data_.extended_override;
  frame_durations_override_ = backup_data_.frame_durations_override;
  frame_groups_override_ = backup_data_.frame_groups_override;
  dat_format_ = backup_data_.dat_format;
  custom_items_db_path_ = backup_data_.custom_items_db_path;
  custom_items_xml_path_ = backup_data_.custom_items_xml_path;
}

} // namespace Domain
} // namespace MapEditor
