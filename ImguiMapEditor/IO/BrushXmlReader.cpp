/**
 * @file BrushXmlReader.cpp
 * @brief Implementation of RME-format brush XML parsing.
 */

#include "BrushXmlReader.h"

#include "BrushXmlCommon.h"
#include "XmlUtils.h"
#include <filesystem>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor::IO {

namespace fs = std::filesystem;

BrushXmlReader::BrushXmlReader(Dependencies deps) : deps_(std::move(deps)) {}

bool BrushXmlReader::loadFile(const fs::path &path) {
  if (!fs::exists(path)) {
    spdlog::warn("[BrushXmlReader] File not found: {}", path.string());
    return false;
  }

  std::string absPath = fs::absolute(path).string();
  if (loadedFiles_.contains(absPath)) {
    return true;
  }
  loadedFiles_.insert(absPath);

  pugi::xml_document doc;
  std::string error;
  pugi::xml_node root = XmlUtils::loadXmlFile(path, "brushes", doc, error);
  if (!root) {
    root = XmlUtils::loadXmlFile(path, "materials", doc, error);
    if (!root) {
      spdlog::error("[BrushXmlReader] {}", error);
      return false;
    }
  }

  lastLoadCount_ = 0;
  parseBrushesRoot(root, path);
  spdlog::info("[BrushXmlReader] Loaded {} brushes from {}", lastLoadCount_,
               path.filename().string());
  return true;
}

size_t BrushXmlReader::loadDirectory(const fs::path &dir) {
  if (!fs::is_directory(dir)) {
    return 0;
  }

  size_t totalLoaded = 0;
  for (const auto &entry : fs::directory_iterator(dir)) {
    if (entry.is_regular_file() && entry.path().extension() == ".xml" &&
        loadFile(entry.path())) {
      totalLoaded += lastLoadCount_;
    }
  }
  return totalLoaded;
}

void BrushXmlReader::parseBrushesRoot(const pugi::xml_node &root,
                                      const fs::path &sourceFile) {
  for (const auto child : root.children()) {
    const std::string_view nodeName = child.name();
    if (equalsIgnoreCaseAscii(nodeName, "brush") ||
        equalsIgnoreCaseAscii(nodeName, "ground") ||
        equalsIgnoreCaseAscii(nodeName, "wall") ||
        equalsIgnoreCaseAscii(nodeName, "doodad") ||
        equalsIgnoreCaseAscii(nodeName, "table") ||
        equalsIgnoreCaseAscii(nodeName, "carpet")) {
      parseBrush(child, sourceFile);
    }
  }
}

void BrushXmlReader::parseBrush(const pugi::xml_node &node,
                                const fs::path &sourceFile) {
  const std::string name = node.attribute("name").as_string();
  if (name.empty() || !deps_.brushRegistry) {
    return;
  }
  if (equalsIgnoreCaseAscii(name, "all") ||
      equalsIgnoreCaseAscii(name, "none")) {
    spdlog::warn("[BrushXmlReader] Rejecting reserved brush name '{}' in {}",
                 name, sourceFile.filename().string());
    return;
  }

  std::string typeStr = node.attribute("type").as_string();
  if (typeStr.empty()) {
    typeStr = node.name();
  }

  const uint32_t lookId = parseItemIdAttribute(node, "server_lookid");

  if (equalsIgnoreCaseAscii(typeStr, "ground") ||
      equalsIgnoreCaseAscii(typeStr, "border")) {
    parseGroundBrush(node, name, lookId, sourceFile);
  } else if (equalsIgnoreCaseAscii(typeStr, "wall")) {
    parseWallBrush(node, name, lookId, sourceFile);
  } else if (equalsIgnoreCaseAscii(typeStr, "wall decoration")) {
    parseWallDecorationBrush(node, name, lookId, sourceFile);
  } else if (equalsIgnoreCaseAscii(typeStr, "doodad")) {
    parseDoodadBrush(node, name, lookId, sourceFile);
  } else if (equalsIgnoreCaseAscii(typeStr, "table")) {
    parseTableBrush(node, name, lookId, sourceFile);
  } else if (equalsIgnoreCaseAscii(typeStr, "carpet")) {
    parseCarpetBrush(node, name, lookId, sourceFile);
  } else {
    spdlog::debug("[BrushXmlReader] Unsupported brush type '{}' for '{}'",
                  typeStr, name);
  }
}

} // namespace MapEditor::IO
