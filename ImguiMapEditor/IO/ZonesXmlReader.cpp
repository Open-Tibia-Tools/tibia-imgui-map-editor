#include "ZonesXmlReader.h"
#include "Utils/PathUtf8.h"
#include "Utils/AsciiStringUtils.h"
#include "XmlUtils.h"
#include <format>
#include <spdlog/spdlog.h>
#include <string>
#include <unordered_set>

namespace MapEditor::IO {

ZonesXmlReader::Result ZonesXmlReader::read(const std::filesystem::path &path,
                                            Domain::ChunkedMap &map) {
  Result result;
  pugi::xml_document doc;

  pugi::xml_node root = XmlUtils::loadXmlFile(path, "zones", doc, result.error);
  if (!root) {
    return result;
  }

  std::unordered_set<uint16_t> seen_ids;
  std::unordered_set<std::string> seen_names;
  for (const auto &[existing_id, existing_name] : map.getZones()) {
    seen_ids.insert(existing_id);
    seen_names.insert(existing_name);
  }

  const std::string path_utf8 = Utils::fromUtf8Path(path);
  auto pushWarn = [&](std::string msg) {
    spdlog::warn("{}", msg);
    result.warnings.push_back(std::move(msg));
  };

  for (pugi::xml_node zoneNode : root.children("zone")) {
    const std::string name = zoneNode.attribute("name").as_string();
    std::optional<int64_t> parsed_id;
    const pugi::xml_attribute zid_attr = zoneNode.attribute("zoneid");
    if (zid_attr) {
      parsed_id = parseInteger<int64_t>(zid_attr.value());
    } else if (zoneNode.attribute("id")) {
      pushWarn(std::format(
          "ZonesXmlReader: Skipping zone '{}' using non-canonical 'id' "
          "attribute (Canary/Crystal require 'zoneid') in '{}'",
          name, path_utf8));
      continue;
    }

    if (name.empty() || !parsed_id || *parsed_id <= 0 || *parsed_id > 0xFFFF) {
      pushWarn(std::format(
          "ZonesXmlReader: Skipping malformed zone (name='{}', zoneid='{}') in '{}'",
          name, zid_attr ? zid_attr.value() : "<missing>", path_utf8));
      continue;
    }

    if (Utils::equalsIgnoreCaseAscii(name, "default")) {
      pushWarn(std::format(
          "ZonesXmlReader: Skipping reserved zone name '{}' (zoneid={}) in '{}'",
          name, *parsed_id, path_utf8));
      continue;
    }

    const uint16_t id = static_cast<uint16_t>(*parsed_id);
    if (seen_ids.contains(id) || seen_names.contains(name)) {
      pushWarn(std::format(
          "ZonesXmlReader: Skipping duplicate zone (zoneid={}, name='{}') in '{}'",
          id, name, path_utf8));
      continue;
    }

    seen_ids.insert(id);
    seen_names.insert(name);
    map.addZone(id, name);
    result.zones_loaded++;
  }

  result.success = true;
  return result;
}

} // namespace MapEditor::IO
