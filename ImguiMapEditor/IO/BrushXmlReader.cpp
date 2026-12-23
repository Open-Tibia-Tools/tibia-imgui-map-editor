/**
 * @file BrushXmlReader.cpp
 * @brief Implementation of RME-format brush XML parsing.
 */

#include "BrushXmlReader.h"

#include "../Brushes/BrushRegistry.h"
#include "../Brushes/Behaviors/WeightedSelection.h"
#include "../Brushes/Types/CarpetBrush.h"
#include "../Brushes/Types/DoodadBrush.h"
#include "../Brushes/Types/GroundBrush.h"
#include "../Brushes/Types/WallDecorationBrush.h"
#include "../Brushes/Types/TableBrush.h"
#include "../Brushes/Types/WallBrush.h"
#include "DoodadXmlHelper.h"

#include "XmlUtils.h"
#include <algorithm>
#include <charconv>
#include <optional>
#include <spdlog/spdlog.h>
#include <system_error>
#include <string_view>

#include "BrushXmlReaderHelpers.h"

namespace MapEditor::IO {

namespace fs = std::filesystem;
using namespace Brushes;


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
  spdlog::info("[BrushXmlReader] Loaded {} brushes from {}",
               lastLoadCount_, path.filename().string());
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
    if (nodeName == "brush" || nodeName == "ground" || nodeName == "wall" ||
        nodeName == "doodad" || nodeName == "table" || nodeName == "carpet") {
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

  const uint32_t lookId = node.attribute("server_lookid").as_uint(0);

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
    return;
  }

  ++lastLoadCount_;
}

} // namespace MapEditor::IO
