#include "ZonesXmlReader.h"
#include "IO/SidecarPathUtils.h"
#include "XmlUtils.h"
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

  const std::string path_utf8 = fromUtf8Path(path);
  for (pugi::xml_node zoneNode : root.children("zone")) {
    const std::string name = zoneNode.attribute("name").as_string();
    long long raw_id = -1;
    if (auto attr = zoneNode.attribute("zoneid")) {
      raw_id = attr.as_llong(-1);
    } else if (auto attr = zoneNode.attribute("id")) {
      raw_id = attr.as_llong(-1);
    }

    if (name.empty() || raw_id <= 0 || raw_id > 0xFFFF) {
      spdlog::warn("ZonesXmlReader: Skipping malformed zone (name='{}', id={}) in '{}'",
                   name, raw_id, path_utf8);
      continue;
    }

    const uint16_t id = static_cast<uint16_t>(raw_id);
    if (seen_ids.contains(id) || seen_names.contains(name)) {
      spdlog::warn("ZonesXmlReader: Skipping duplicate zone (id={}, name='{}') in '{}'",
                   id, name, path_utf8);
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
