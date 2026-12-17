#include "ZonesXmlReader.h"
#include "XmlUtils.h"
#include <spdlog/spdlog.h>

namespace MapEditor::IO {

ZonesXmlReader::Result ZonesXmlReader::read(const std::filesystem::path &path,
                                            Domain::ChunkedMap &map) {
  Result result;
  pugi::xml_document doc;

  pugi::xml_node root = XmlUtils::loadXmlFile(path, "zones", doc, result.error);
  if (!root) {
    return result;
  }

  for (pugi::xml_node zoneNode : root.children("zone")) {
    const std::string name = zoneNode.attribute("name").as_string();
    unsigned int raw_id = 0;
    if (auto attr = zoneNode.attribute("zoneid")) {
      raw_id = attr.as_uint();
    } else if (auto attr = zoneNode.attribute("id")) {
      raw_id = attr.as_uint();
    }

    if (name.empty() || raw_id == 0 || raw_id > 0xFFFF) {
      spdlog::warn("ZonesXmlReader: Skipping malformed zone (name='{}', id={})",
                   name, raw_id);
      continue;
    }

    map.addZone(static_cast<uint16_t>(raw_id), name);
    result.zones_loaded++;
  }

  result.success = true;
  return result;
}

} // namespace MapEditor::IO
