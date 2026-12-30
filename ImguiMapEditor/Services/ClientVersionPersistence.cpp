#include "ClientVersionPersistence.h"
#include "IO/AtomicFile.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <charconv>
#include <format>
#include <fstream>
#include <limits>
#include <spdlog/spdlog.h>
#include <sstream>
#include <string_view>
#include <system_error>
#include <toml++/toml.hpp>

namespace MapEditor {
namespace Services {

namespace {

uint32_t parseHexU32(std::string_view raw, std::string_view field_name,
                     std::string_view client_label) {
  std::string_view sv = Utils::trimAsciiWhitespace(raw);
  if (sv.empty()) return 0;
  if (sv.starts_with("0x") || sv.starts_with("0X")) {
    sv.remove_prefix(2);
  }
  if (sv.empty()) return 0;

  uint64_t parsed = 0;
  const char *begin = sv.data();
  const char *end = sv.data() + sv.size();
  const auto [ptr, ec] = std::from_chars(begin, end, parsed, 16);
  if (ec != std::errc{} || ptr != end) {
    spdlog::warn("Invalid {} '{}' for client '{}'", field_name, raw, client_label);
    return 0;
  }
  if (parsed > std::numeric_limits<uint32_t>::max()) {
    spdlog::warn("{} '{}' for client '{}' exceeds uint32_t range",
                 field_name, raw, client_label);
    return 0;
  }
  return static_cast<uint32_t>(parsed);
}

std::string formatHexU32(uint32_t value) {
  return std::format("{:08X}", value);
}

uint32_t readU32(const toml::table &tbl, std::string_view key, uint32_t fallback = 0) {
  if (const auto val = tbl[key].value<int64_t>()) {
    if (*val >= 0 && *val <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
      return static_cast<uint32_t>(*val);
    }
  }
  return fallback;
}

std::string readString(const toml::table &tbl, std::string_view key,
                       std::string_view fallback = {}) {
  if (const auto val = tbl[key].value<std::string>()) {
    return *val;
  }
  return std::string(fallback);
}

std::vector<uint32_t> parseOtbmVersions(const toml::table &tbl,
                                        std::string_view client_label) {
  std::vector<uint32_t> result;
  const auto *arr = tbl["otbmVersions"].as_array();
  if (!arr) return result;

  result.reserve(arr->size());
  constexpr int64_t kMaxDisplayOtbm =
      static_cast<int64_t>(Domain::kOtbmVersionMax + 1u);
  for (const auto &elem : *arr) {
    const auto raw = elem.value<int64_t>();
    if (!raw.has_value()) continue;
    // TOML stores 1-based OTBM versions [1..kOtbmVersionMax+1];
    // internal Domain/IO uses 0-based [0..kOtbmVersionMax].
    if (*raw >= 1 && *raw <= kMaxDisplayOtbm) {
      result.push_back(static_cast<uint32_t>(*raw - 1));
    } else {
      spdlog::warn("Ignoring out-of-range otbmVersion {} for client '{}' (expected 1..{})",
                   *raw, client_label, kMaxDisplayOtbm);
    }
  }
  return result;
}

Domain::ItemDataSource parseConfigType(const toml::table &tbl,
                                       std::string_view client_label) {
  const std::string raw = readString(tbl, "configType", "otb");
  if (const auto parsed = Domain::itemDataSourceFromConfigType(raw)) {
    return *parsed;
  }
  spdlog::warn("Unknown configType '{}' for client '{}', falling back to 'otb'",
               raw, client_label);
  return Domain::ItemDataSource::OTB;
}

Domain::DatFormat parseDatFormat(const toml::table &tbl,
                                 std::string_view client_label) {
  const std::string raw = readString(tbl, "datFormat");
  if (raw.empty()) return Domain::DatFormat::Unknown;
  const Domain::DatFormat fmt = Domain::datFormatFromString(raw);
  if (fmt == Domain::DatFormat::Unknown) {
    spdlog::warn("Unknown datFormat '{}' for client '{}'", raw, client_label);
  }
  return fmt;
}

std::string escapeTomlString(std::string_view input) {
  std::string out;
  out.reserve(input.size() + 2);
  out.push_back('"');
  const size_t n = input.size();
  size_t i = 0;
  while (i < n) {
    const unsigned char b0 = static_cast<unsigned char>(input[i]);
    if (b0 < 0x80u) {
      switch (b0) {
      case '\\': out += "\\\\"; break;
      case '"':  out += "\\\""; break;
      case '\b': out += "\\b"; break;
      case '\t': out += "\\t"; break;
      case '\n': out += "\\n"; break;
      case '\f': out += "\\f"; break;
      case '\r': out += "\\r"; break;
      default:
        if (b0 < 0x20u || b0 == 0x7Fu) {
          out += std::format("\\u{:04X}", static_cast<unsigned int>(b0));
        } else {
          out.push_back(static_cast<char>(b0));
        }
        break;
      }
      ++i;
      continue;
    }

    size_t seq_len = 0;
    if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1u < n &&
        (static_cast<unsigned char>(input[i + 1u]) & 0xC0u) == 0x80u) {
      seq_len = 2u;
    } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2u < n) {
      const unsigned char b1 = static_cast<unsigned char>(input[i + 1u]);
      const unsigned char b2 = static_cast<unsigned char>(input[i + 2u]);
      const bool valid_b1 =
          (b0 == 0xE0u) ? (b1 >= 0xA0u && b1 <= 0xBFu)
                        : (b0 == 0xEDu ? (b1 >= 0x80u && b1 <= 0x9Fu)
                                       : ((b1 & 0xC0u) == 0x80u));
      if (valid_b1 && (b2 & 0xC0u) == 0x80u) {
        seq_len = 3u;
      }
    } else if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3u < n) {
      const unsigned char b1 = static_cast<unsigned char>(input[i + 1u]);
      const unsigned char b2 = static_cast<unsigned char>(input[i + 2u]);
      const unsigned char b3 = static_cast<unsigned char>(input[i + 3u]);
      const bool valid_b1 =
          (b0 == 0xF0u) ? (b1 >= 0x90u && b1 <= 0xBFu)
                        : (b0 == 0xF4u ? (b1 >= 0x80u && b1 <= 0x8Fu)
                                       : ((b1 & 0xC0u) == 0x80u));
      if (valid_b1 && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
        seq_len = 4u;
      }
    }

    if (seq_len > 0u) {
      out.append(input.substr(i, seq_len));
      i += seq_len;
    } else {
      out += "\\uFFFD";
      ++i;
    }
  }
  out.push_back('"');
  return out;
}

std::string stripPathIfAbsolute(const std::string &path_str) {
  if (path_str.empty()) return {};
  const std::filesystem::path p = Utils::toUtf8Path(path_str);
  return p.is_absolute() ? Utils::fromUtf8Path(p.filename()) : path_str;
}

void appendClientTomlEntry(std::ostringstream &out,
                           const Domain::ClientVersion &client,
                           std::optional<uint32_t> index_value,
                           bool is_default,
                           bool strip_local_paths) {
  out << "[[clients]]\n";
  if (index_value.has_value()) {
    out << "index = " << *index_value << '\n';
  }
  out << "name = " << escapeTomlString(client.getName()) << '\n';
  out << "version = " << client.getVersion() << '\n';
  if (!client.getDescription().empty()) {
    out << "description = " << escapeTomlString(client.getDescription()) << '\n';
  }
  out << "configType = "
      << escapeTomlString(Domain::itemDataSourceToConfigType(client.getDataSource())) << '\n';

  const auto fmt_str = Domain::datFormatToString(client.getDatFormat());
  if (!fmt_str.empty()) {
    out << "datFormat = " << escapeTomlString(fmt_str) << '\n';
  }

  out << "otbId = " << client.getOtbVersion() << '\n';
  out << "otbMajor = " << client.getOtbMajor() << '\n';

  const auto &otbm_versions = client.getMapVersionsSupported();
  if (!otbm_versions.empty()) {
    out << "otbmVersions = [";
    bool first = true;
    for (uint32_t raw : otbm_versions) {
      if (raw < Domain::kOtbmVersionMin || raw > Domain::kOtbmVersionMax) continue;
      if (!first) out << ", ";
      first = false;
      out << (raw + 1u);
    }
    out << "]\n";
  }

  out << "datSignature = " << escapeTomlString(formatHexU32(client.getDatSignature())) << '\n';
  out << "sprSignature = " << escapeTomlString(formatHexU32(client.getSprSignature())) << '\n';

  if (!client.getDataDirectory().empty()) {
    out << "dataDirectory = " << escapeTomlString(client.getDataDirectory()) << '\n';
  }

  const std::string metadata_file =
      strip_local_paths ? stripPathIfAbsolute(client.getMetadataFile())
                        : client.getMetadataFile();
  const std::string sprites_file =
      strip_local_paths ? stripPathIfAbsolute(client.getSpritesFile())
                        : client.getSpritesFile();

  if (!strip_local_paths && !client.getClientPath().empty()) {
    out << "clientPath = " << escapeTomlString(Utils::fromUtf8Path(client.getClientPath())) << '\n';
  }
  if (!metadata_file.empty()) {
    out << "metadataFile = " << escapeTomlString(metadata_file) << '\n';
  }
  if (!sprites_file.empty()) {
    out << "spritesFile = " << escapeTomlString(sprites_file) << '\n';
  }
  if (!strip_local_paths && !client.getCustomItemsDbPath().empty()) {
    out << "itemsDbFile = " << escapeTomlString(Utils::fromUtf8Path(client.getCustomItemsDbPath())) << '\n';
  }
  if (!strip_local_paths && !client.getCustomItemsXmlPath().empty()) {
    out << "itemsXmlFile = " << escapeTomlString(Utils::fromUtf8Path(client.getCustomItemsXmlPath())) << '\n';
  }

  out << "transparency = " << (client.isTransparent() ? "true" : "false") << '\n';
  out << "extended = " << (client.supportsExtendedSprites() ? "true" : "false") << '\n';
  out << "frameDurations = " << (client.supportsFrameDurations() ? "true" : "false") << '\n';
  out << "frameGroups = " << (client.supportsFrameGroups() ? "true" : "false") << '\n';
  if (is_default) {
    out << "default = true\n";
  }
  out << '\n';
}

bool parseTomlFile(const std::filesystem::path &path, toml::table &out_tbl,
                   std::string *out_error) {
  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);
  if (ec || !exists) {
    const std::string msg =
        ec ? std::format("Failed to access '{}': {}", Utils::fromUtf8Path(path),
                         Utils::formatErrorCode(ec))
           : std::format("File not found: {}", Utils::fromUtf8Path(path));
    if (out_error) *out_error = msg;
    spdlog::error("ClientVersionPersistence: {}", msg);
    return false;
  }

  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    const std::string msg = std::format("Failed to open file: {}", Utils::fromUtf8Path(path));
    if (out_error) *out_error = msg;
    spdlog::error("ClientVersionPersistence: {}", msg);
    return false;
  }

  try {
    out_tbl = toml::parse(file, Utils::toGenericUtf8Path(path));
    return true;
  } catch (const toml::parse_error &e) {
    const std::string msg = std::format("Failed to parse TOML '{}': {}",
                                        Utils::fromUtf8Path(path.filename()), e.description());
    if (out_error) *out_error = msg;
    spdlog::error("ClientVersionPersistence: {}", msg);
    return false;
  }
}

std::optional<Domain::ClientVersion> parseClientVersionTable(
    const toml::table &entry, std::string *out_error) {
  const std::string name = readString(entry, "name");
  const uint32_t version_number = readU32(entry, "version", 0);

  if (name.empty()) {
    const std::string msg = "Client entry is missing a non-empty 'name'";
    if (out_error) *out_error = msg;
    spdlog::warn("ClientVersionPersistence: skipping entry with empty name");
    return std::nullopt;
  }
  if (version_number == 0) {
    const std::string msg = std::format("Client '{}' has invalid version 0", name);
    if (out_error) *out_error = msg;
    spdlog::warn("ClientVersionPersistence: skipping client '{}' with version == 0", name);
    return std::nullopt;
  }

  uint32_t index = readU32(entry, "index", version_number);
  if (index == 0) {
    index = version_number;
  }
  const uint32_t otb_id = readU32(entry, "otbId", 0);
  const uint32_t otb_major = readU32(entry, "otbMajor", 0);
  const std::string description = readString(entry, "description", "Client " + name);

  Domain::ClientVersion cv(index, version_number, name, otb_id);
  cv.setIndex(index);
  cv.setOtbMajor(otb_major);
  cv.setDescription(description);
  cv.setDataSource(parseConfigType(entry, name));
  cv.setDatFormat(parseDatFormat(entry, name));
  cv.setMapVersionsSupported(parseOtbmVersions(entry, name));
  cv.setDatSignature(parseHexU32(readString(entry, "datSignature"), "datSignature", name));
  cv.setSprSignature(parseHexU32(readString(entry, "sprSignature"), "sprSignature", name));
  cv.setDataDirectory(readString(entry, "dataDirectory"));
  cv.setClientPath(Utils::toUtf8Path(readString(entry, "clientPath")));
  cv.setMetadataFile(readString(entry, "metadataFile"));
  cv.setSpritesFile(readString(entry, "spritesFile"));
  cv.setCustomItemsDbPath(Utils::toUtf8Path(readString(entry, "itemsDbFile")));
  cv.setCustomItemsXmlPath(Utils::toUtf8Path(readString(entry, "itemsXmlFile")));
  cv.setTransparent(entry["transparency"].value_or(false));
  if (const auto ext = entry["extended"].value<bool>()) {
    cv.setExtended(*ext);
  }
  if (const auto dur = entry["frameDurations"].value<bool>()) {
    cv.setFrameDurations(*dur);
  }
  if (const auto grp = entry["frameGroups"].value<bool>()) {
    cv.setFrameGroups(*grp);
  }
  cv.setDefault(entry["default"].value_or(false));
  return cv;
}

} // namespace

std::pair<std::map<uint32_t, Domain::ClientVersion>, uint32_t>
ClientVersionPersistence::loadFromToml(const std::filesystem::path &path) {
  std::map<uint32_t, Domain::ClientVersion> versions;
  uint32_t default_index = 0;

  toml::table root;
  if (!parseTomlFile(path, root, nullptr)) {
    return {versions, default_index};
  }

  const auto *clients_arr = root["clients"].as_array();
  if (!clients_arr) {
    spdlog::error("Invalid {} structure: missing '[[clients]]' array",
                  Utils::fromUtf8Path(path.filename()));
    return {versions, default_index};
  }

  for (const auto &node : *clients_arr) {
    const auto *entry = node.as_table();
    if (!entry) continue;

    auto parsed = parseClientVersionTable(*entry, nullptr);
    if (!parsed.has_value()) continue;

    const uint32_t idx = parsed->getIndex();
    if (versions.find(idx) != versions.end()) {
      spdlog::warn("Duplicate client index {} ('{}') in {}, skipping",
                   idx, parsed->getName(), Utils::fromUtf8Path(path.filename()));
      continue;
    }

    if (parsed->isDefault() && default_index == 0) {
      default_index = idx;
      parsed->setDefault(true);
    } else {
      parsed->setDefault(false);
    }

    versions.emplace(idx, std::move(*parsed));
  }

  spdlog::info("Loaded {} client versions from {}", versions.size(), Utils::fromUtf8Path(path));
  return {versions, default_index};
}

bool ClientVersionPersistence::saveToToml(
    const std::filesystem::path &path,
    const std::map<uint32_t, Domain::ClientVersion> &versions,
    uint32_t default_index,
    std::string *out_error) {
  std::ostringstream out;
  out << "# Tibia ImGui Map Editor - Saved Client Profiles\n\n";

  for (const auto &[index, client] : versions) {
    const bool is_def = (default_index != 0 && index == default_index);
    appendClientTomlEntry(out, client, index, is_def, false);
  }

  const auto result = IO::writeFileAtomically(path, out.str(), true);
  if (!result.ok) {
    if (out_error) *out_error = result.error;
    spdlog::error("Failed to save clients to {}: {}", Utils::fromUtf8Path(path), result.error);
    return false;
  }

  spdlog::info("Saved {} clients to {}", versions.size(), Utils::fromUtf8Path(path));
  return true;
}

std::vector<Domain::ClientTemplate> ClientVersionPersistence::loadTemplatesFromToml(
    const std::filesystem::path &path) {
  std::vector<Domain::ClientTemplate> templates;

  toml::table root;
  if (!parseTomlFile(path, root, nullptr)) {
    return templates;
  }

  const auto *clients_arr = root["clients"].as_array();
  if (!clients_arr) {
    spdlog::error("Invalid templates file {}: missing '[[clients]]' array",
                  Utils::fromUtf8Path(path.filename()));
    return templates;
  }

  templates.reserve(clients_arr->size());
  for (const auto &node : *clients_arr) {
    const auto *entry = node.as_table();
    if (!entry) continue;

    const uint32_t ver = readU32(*entry, "version", 0);
    if (ver == 0) {
      spdlog::warn("Skipping template with version == 0 in {}", Utils::fromUtf8Path(path.filename()));
      continue;
    }

    Domain::ClientTemplate tpl;
    tpl.version = ver;
    tpl.name = readString(*entry, "name");
    tpl.description = readString(*entry, "description");
    tpl.data_source = parseConfigType(*entry, tpl.name);
    tpl.dat_format = parseDatFormat(*entry, tpl.name);
    tpl.otb_id = readU32(*entry, "otbId", 0);
    tpl.otb_major = readU32(*entry, "otbMajor", 0);
    tpl.otbm_versions = parseOtbmVersions(*entry, tpl.name);
    tpl.dat_signature = parseHexU32(readString(*entry, "datSignature"), "datSignature", tpl.name);
    tpl.spr_signature = parseHexU32(readString(*entry, "sprSignature"), "sprSignature", tpl.name);
    tpl.transparency = (*entry)["transparency"].value_or(false);
    tpl.extended = (*entry)["extended"].value_or(false);
    tpl.frame_durations = (*entry)["frameDurations"].value_or(false);
    tpl.frame_groups = (*entry)["frameGroups"].value_or(false);
    tpl.data_directory = readString(*entry, "dataDirectory");
    tpl.metadata_file = readString(*entry, "metadataFile");
    tpl.sprites_file = readString(*entry, "spritesFile");
    tpl.items_xml_file = readString(*entry, "itemsXmlFile");
    tpl.is_default = (*entry)["default"].value_or(false);

    templates.push_back(std::move(tpl));
  }

  return templates;
}

bool ClientVersionPersistence::exportProfileToToml(
    const std::filesystem::path &path,
    const Domain::ClientVersion &profile,
    bool strip_local_paths,
    std::string *out_error) {
  std::ostringstream out;
  out << "# Tibia ImGui Map Editor - Exported Client Profile\n\n";
  appendClientTomlEntry(out, profile, std::nullopt, profile.isDefault(), strip_local_paths);

  const auto result = IO::writeFileAtomically(path, out.str(), false);
  if (!result.ok) {
    if (out_error) *out_error = result.error;
    spdlog::error("Failed to export client profile to {}: {}", Utils::fromUtf8Path(path), result.error);
    return false;
  }

  spdlog::info("Exported client profile '{}' to {}", profile.getName(), Utils::fromUtf8Path(path));
  return true;
}

std::optional<Domain::ClientVersion> ClientVersionPersistence::importProfileFromToml(
    const std::filesystem::path &path,
    std::string *out_error) {
  toml::table root;
  if (!parseTomlFile(path, root, out_error)) {
    return std::nullopt;
  }

  const toml::table *entry = nullptr;
  if (const auto *arr = root["clients"].as_array()) {
    if (arr->empty() || !arr->get(0)->is_table()) {
      const std::string msg = "Profile TOML has an empty '[[clients]]' list";
      if (out_error) *out_error = msg;
      return std::nullopt;
    }
    entry = arr->get(0)->as_table();
  } else if (const auto *tbl = root["client"].as_table()) {
    entry = tbl;
  } else if (root.contains("name") || root.contains("version")) {
    entry = &root;
  } else {
    const std::string msg = "Profile TOML is missing '[[clients]]' or client fields";
    if (out_error) *out_error = msg;
    return std::nullopt;
  }

  return parseClientVersionTable(*entry, out_error);
}

} // namespace Services
} // namespace MapEditor
