#include "ZonesXmlWriter.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <pugixml.hpp>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor::IO {

bool ZonesXmlWriter::write(const std::filesystem::path &path,
                           const Domain::ChunkedMap &map,
                           std::string *error_out,
                           const std::function<bool()> &is_cancelled) {
  if (is_cancelled && is_cancelled()) {
    if (error_out) {
      *error_out = "Cancelled";
    }
    return false;
  }
  if (path.empty()) {
    if (error_out) {
      *error_out = "Zones XML output path is empty";
    }
    return false;
  }

  const auto parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      if (error_out) {
        *error_out = "Failed to create directory '" + Utils::fromUtf8Path(parent) +
                     "': " + Utils::formatErrorCode(ec);
      }
      return false;
    }
  }

  pugi::xml_document doc;
  pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
  if (!decl) {
    if (error_out) {
      *error_out = "Failed to create XML declaration for '" + Utils::fromUtf8Path(path) + "'";
    }
    return false;
  }
  decl.append_attribute("version") = "1.0";
  decl.append_attribute("encoding") = "UTF-8";

  pugi::xml_node root = doc.append_child("zones");
  if (!root) {
    if (error_out) {
      *error_out = "Failed to create <zones> root node for '" + Utils::fromUtf8Path(path) + "'";
    }
    return false;
  }

  std::vector<std::pair<uint16_t, std::string>> sorted;
  const auto &zones = map.getZones();
  sorted.reserve(zones.size());
  for (const auto &[id, name] : zones) {
    sorted.emplace_back(id, name);
  }
  std::sort(sorted.begin(), sorted.end(),
            [](const auto &a, const auto &b) { return a.first < b.first; });

  size_t zone_iter = 0u;
  for (const auto &[id, name] : sorted) {
    if ((zone_iter++ & 0x3Fu) == 0u && is_cancelled && is_cancelled()) {
      if (error_out) {
        *error_out = "Cancelled";
      }
      return false;
    }
    pugi::xml_node zoneNode = root.append_child("zone");
    zoneNode.append_attribute("name") = name.c_str();
    zoneNode.append_attribute("zoneid") = id;
  }

  if (is_cancelled && is_cancelled()) {
    if (error_out) {
      *error_out = "Cancelled";
    }
    return false;
  }

  if (!doc.save_file(path.c_str(), "\t", pugi::format_default,
                     pugi::encoding_utf8)) {
    if (error_out) {
      *error_out = "Failed to write zones XML to '" + Utils::fromUtf8Path(path) + "'";
    }
    return false;
  }
  return true;
}

} // namespace MapEditor::IO
