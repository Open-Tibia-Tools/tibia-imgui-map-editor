#include "ZonesXmlWriter.h"
#include <algorithm>
#include <pugixml.hpp>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor::IO {

bool ZonesXmlWriter::write(const std::filesystem::path &path,
                           const Domain::ChunkedMap &map) {
  std::error_code ec;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }

  pugi::xml_document doc;
  pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
  if (!decl) {
    return false;
  }
  decl.append_attribute("version") = "1.0";
  decl.append_attribute("encoding") = "UTF-8";

  pugi::xml_node root = doc.append_child("zones");

  std::vector<std::pair<uint16_t, std::string>> sorted;
  const auto &zones = map.getZones();
  sorted.reserve(zones.size());
  for (const auto &[id, name] : zones) {
    sorted.emplace_back(id, name);
  }
  std::sort(sorted.begin(), sorted.end(),
            [](const auto &a, const auto &b) { return a.first < b.first; });

  for (const auto &[id, name] : sorted) {
    pugi::xml_node zoneNode = root.append_child("zone");
    zoneNode.append_attribute("name") = name.c_str();
    zoneNode.append_attribute("zoneid") = id;
  }

  return doc.save_file(path.c_str(), "\t", pugi::format_default,
                       pugi::encoding_utf8);
}

} // namespace MapEditor::IO
