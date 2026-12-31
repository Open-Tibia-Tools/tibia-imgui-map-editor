#include "IO/OtCreatureXmlReader.h"

#include "IO/OutfitXmlParser.h"
#include "IO/SidecarPathUtils.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <format>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace MapEditor::IO {

namespace {

constexpr int kMaxIncludeDepth = 2;

[[nodiscard]] pugi::xml_node findFirstElement(const pugi::xml_document &doc) noexcept {
  for (const pugi::xml_node child : doc.children()) {
    if (child.type() == pugi::node_element) {
      return child;
    }
  }
  return {};
}

[[nodiscard]] bool looksLikeSpawnContainer(const pugi::xml_node &root) noexcept {
  for (const pugi::xml_node child : root.children()) {
    if (child.type() != pugi::node_element) {
      continue;
    }
    if (Detail::findOutfitAttrIgnoreCase(child, "centerx") ||
        Detail::findOutfitAttrIgnoreCase(child, "centery")) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] std::string normalizePathKey(const std::filesystem::path &path) {
  return Utils::pathComparisonKey(path);
}

[[nodiscard]] std::unique_ptr<Domain::CreatureType>
makeCreatureFromNode(const pugi::xml_node &node, const std::string &name,
                     bool isNpc, std::vector<std::string> &warnings) {
  if (name.empty()) {
    warnings.push_back("Skipping creature definition with empty name");
    return nullptr;
  }
  auto ct = std::make_unique<Domain::CreatureType>();
  ct->name = name;
  ct->is_npc = isNpc;
  ct->missing = false;
  ct->standard = false;
  ct->outfit = parseOutfitXml(
      node,
      OutfitXmlParseOptions{
          .context_name = ct->name,
          .parse_child_look_node = true,
      },
      &warnings);
  return ct;
}

bool parseStandaloneFile(const std::filesystem::path &path,
                         std::string_view preferredName,
                         std::optional<bool> expectedIsNpc,
                         std::unordered_set<std::string> &visited,
                         OtCreatureXmlResult &result) {
  const std::string key = normalizePathKey(path);
  if (!visited.insert(key).second) {
    result.warnings.push_back(
        std::format("Skipped duplicate/cyclic XML include '{}'",
                    Utils::fromUtf8Path(path)));
    return true;
  }

  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec) || ec) {
    result.warnings.push_back(
        std::format("Referenced creature XML file not found: '{}'",
                    Utils::fromUtf8Path(path)));
    return false;
  }

  pugi::xml_document doc;
  const auto parseRes = doc.load_file(path.c_str());
  if (!parseRes) {
    result.warnings.push_back(
        std::format("Failed to parse '{}': {}", Utils::fromUtf8Path(path),
                    parseRes.description()));
    return false;
  }

  const pugi::xml_node root = findFirstElement(doc);
  if (!root) {
    result.warnings.push_back(
        std::format("Empty XML file '{}'", Utils::fromUtf8Path(path)));
    return false;
  }

  const std::string_view rootName = root.name();
  const bool isMonster = Utils::equalsIgnoreCaseAscii(rootName, "monster");
  const bool isNpc = Utils::equalsIgnoreCaseAscii(rootName, "npc");
  if (!isMonster && !isNpc) {
    result.warnings.push_back(
        std::format("Expected <monster> or <npc> root in '{}', got <{}>",
                    Utils::fromUtf8Path(path), rootName));
    return false;
  }

  // Respect the standalone file's own root element (<npc> vs <monster>) and
  // warn if the enclosing index section disagreed.
  const bool finalIsNpc = isNpc;
  if (expectedIsNpc.has_value() && *expectedIsNpc != isNpc) {
    result.warnings.push_back(
        std::format("File '{}' has <{}> root inside opposite section; using <{}>",
                    Utils::fromUtf8Path(path), isNpc ? "npc" : "monster",
                    isNpc ? "npc" : "monster"));
  }
  std::string resolvedName;
  if (finalIsNpc) {
    // TFS / Canary / REDUX-WX parity: NPC spawn lookup name is filename stem.
    resolvedName = Utils::fromUtf8Path(path.stem());
    if (resolvedName.empty() && !preferredName.empty()) {
      resolvedName.assign(preferredName);
    }
    if (resolvedName.empty()) {
      if (const auto nameAttr = Detail::findOutfitAttrIgnoreCase(root, "name")) {
        resolvedName = nameAttr.as_string();
      }
    }
    if (!preferredName.empty() && !resolvedName.empty() &&
        !Utils::equalsIgnoreCaseAscii(preferredName, resolvedName)) {
      result.warnings.push_back(std::format(
          "NPC '{}' uses filename stem '{}' for spawn lookup instead of index name '{}'",
          Utils::fromUtf8Path(path), resolvedName, preferredName));
    }
  } else {
    if (!preferredName.empty()) {
      resolvedName.assign(preferredName);
    } else if (const auto nameAttr = Detail::findOutfitAttrIgnoreCase(root, "name")) {
      resolvedName = nameAttr.as_string();
    }
    if (resolvedName.empty()) {
      resolvedName = Utils::fromUtf8Path(path.stem());
    }
  }

  if (auto ct = makeCreatureFromNode(root, resolvedName, finalIsNpc,
                                     result.warnings)) {
    result.creatures.push_back(std::move(ct));
    ++result.files_parsed;
    return true;
  }
  return false;
}

void parseDefinitionDocument(const std::filesystem::path &path, int depth,
                             std::unordered_set<std::string> &visited,
                             OtCreatureXmlResult &result) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec) || ec) {
    result.error = ec ? std::format("Failed to access '{}': {}",
                                    Utils::fromUtf8Path(path),
                                    Utils::formatErrorCode(ec))
                      : std::format("File not found: {}",
                                    Utils::fromUtf8Path(path));
    return;
  }

  const std::string key = normalizePathKey(path);
  if (!visited.insert(key).second) {
    return;
  }

  pugi::xml_document doc;
  const auto parseRes = doc.load_file(path.c_str());
  if (!parseRes) {
    result.error = std::format("XML parse error at offset {}: {}",
                               parseRes.offset, parseRes.description());
    return;
  }

  const pugi::xml_node root = findFirstElement(doc);
  if (!root) {
    result.error = "XML document has no root element";
    return;
  }

  const std::string_view rootName = root.name();
  if (Utils::equalsIgnoreCaseAscii(rootName, "spawns")) {
    result.error =
        "File is a map spawns file (<spawns>), not a creature definition XML. "
        "Switch import mode to 'Map Spawns (XML)'.";
    return;
  }

  if (Utils::equalsIgnoreCaseAscii(rootName, "monster") ||
      Utils::equalsIgnoreCaseAscii(rootName, "npc")) {
    const bool isNpc = Utils::equalsIgnoreCaseAscii(rootName, "npc");
    std::string resolvedName;
    if (isNpc) {
      resolvedName = Utils::fromUtf8Path(path.stem());
      if (resolvedName.empty()) {
        if (const auto a = Detail::findOutfitAttrIgnoreCase(root, "name")) {
          resolvedName = a.as_string();
        }
      }
    } else {
      if (const auto a = Detail::findOutfitAttrIgnoreCase(root, "name")) {
        resolvedName = a.as_string();
      }
      if (resolvedName.empty()) {
        resolvedName = Utils::fromUtf8Path(path.stem());
      }
    }
    if (auto ct =
            makeCreatureFromNode(root, resolvedName, isNpc, result.warnings)) {
      result.creatures.push_back(std::move(ct));
    }
    ++result.files_parsed;
    result.success = true;
    return;
  }

  const bool isCreaturesRoot = Utils::equalsIgnoreCaseAscii(rootName, "creatures");
  const bool isMonstersRoot = Utils::equalsIgnoreCaseAscii(rootName, "monsters");
  const bool isNpcsRoot = Utils::equalsIgnoreCaseAscii(rootName, "npcs");
  if (!isCreaturesRoot && !isMonstersRoot && !isNpcsRoot) {
    result.error = std::format(
        "Unsupported root node <{}>: expected <monster>, <npc>, <monsters>, "
        "<npcs>, or <creatures>",
        rootName);
    return;
  }

  if ((isMonstersRoot || isNpcsRoot) && looksLikeSpawnContainer(root)) {
    result.error = std::format(
        "File is a map spawn placement file (<{}> with centerx/centery), not "
        "creature definitions. Switch import mode to 'Map Spawns (XML)'.",
        rootName);
    return;
  }

  const std::filesystem::path baseDir = path.parent_path();
  auto parseEntry = [&](const pugi::xml_node &node, bool isNpc) {
    const auto fileAttr = Detail::findOutfitAttrIgnoreCase(node, "file");
    const auto nameAttr = Detail::findOutfitAttrIgnoreCase(node, "name");
    const std::string entryName = nameAttr ? std::string(nameAttr.as_string()) : std::string{};

    if (fileAttr && depth < kMaxIncludeDepth) {
      const std::string relStr = fileAttr.as_string();
      if (!isSafeSidecarPath(relStr)) {
        result.warnings.push_back(
            std::format("Ignored unsafe creature include path '{}'", relStr));
        return;
      }
      const std::filesystem::path targetPath = baseDir / Utils::toUtf8Path(relStr);
      const XmlRootPeek targetPeek = XmlUtils::peekRootElement(targetPath);
      if (targetPeek.root_name_lower == "monsters" ||
          targetPeek.root_name_lower == "npcs" ||
          targetPeek.root_name_lower == "creatures") {
        std::string saved_err = std::move(result.error);
        result.error.clear();
        const bool saved_ok = result.success;
        parseDefinitionDocument(targetPath, depth + 1, visited, result);
        if (!result.error.empty()) {
          result.warnings.push_back(std::format(
              "Failed loading nested creature index '{}': {}",
              Utils::fromUtf8Path(targetPath), result.error));
          result.error = std::move(saved_err);
          result.success = saved_ok;
        }
        return;
      }
      (void)parseStandaloneFile(targetPath, entryName, isNpc, visited, result);
      return;
    }

    if (auto ct = makeCreatureFromNode(node, entryName, isNpc, result.warnings)) {
      result.creatures.push_back(std::move(ct));
    }
  };

  for (const pugi::xml_node child : root.children()) {
    if (child.type() != pugi::node_element) {
      continue;
    }
    const std::string_view tag = child.name();
    if (Utils::equalsIgnoreCaseAscii(tag, "monsters")) {
      for (const pugi::xml_node m : child.children()) {
        if (m.type() == pugi::node_element &&
            Utils::equalsIgnoreCaseAscii(m.name(), "monster")) {
          parseEntry(m, false);
        }
      }
    } else if (Utils::equalsIgnoreCaseAscii(tag, "npcs")) {
      for (const pugi::xml_node n : child.children()) {
        if (n.type() == pugi::node_element &&
            Utils::equalsIgnoreCaseAscii(n.name(), "npc")) {
          parseEntry(n, true);
        }
      }
    } else if (Utils::equalsIgnoreCaseAscii(tag, "monster")) {
      parseEntry(child, false);
    } else if (Utils::equalsIgnoreCaseAscii(tag, "npc")) {
      parseEntry(child, true);
    } else if (Utils::equalsIgnoreCaseAscii(tag, "creature")) {
      bool isNpc = isNpcsRoot;
      if (const auto typeAttr = Detail::findOutfitAttrIgnoreCase(child, "type")) {
        isNpc = Utils::equalsIgnoreCaseAscii(typeAttr.as_string(), "npc");
      }
      parseEntry(child, isNpc);
    }
  }

  ++result.files_parsed;
  result.success = true;
}

} // namespace

OtCreatureXmlResult
OtCreatureXmlReader::read(const std::filesystem::path &path) {
  OtCreatureXmlResult result;
  if (path.empty()) {
    result.error = "Source XML path is empty";
    return result;
  }

  std::unordered_set<std::string> visited;
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec) && !ec) {
    const auto xml_files = XmlUtils::collectXmlFiles(path, /*recursive=*/true);
    size_t skipped_spawns = 0;
    for (const auto &file : xml_files) {
      const auto kind = classifyXmlFile(file);
      if (kind == CreatureXmlFileKind::SpawnPlacements) {
        ++skipped_spawns;
        result.warnings.push_back(
            std::format("Skipped spawn placement XML '{}' during directory import",
                        Utils::fromUtf8Path(file)));
        continue;
      }
      if (kind != CreatureXmlFileKind::CreatureDefinitions) {
        continue;
      }
      std::string saved_err = std::move(result.error);
      result.error.clear();
      const bool saved_ok = result.success;
      parseDefinitionDocument(file, 0, visited, result);
      if (!result.error.empty()) {
        result.warnings.push_back(
            std::format("Skipped '{}': {}", Utils::fromUtf8Path(file),
                        result.error));
        result.error = std::move(saved_err);
        result.success = saved_ok;
      }
    }
    if (result.files_parsed == 0) {
      result.success = false;
      result.error =
          skipped_spawns > 0
              ? "Directory contains only map spawn placement XMLs, not creature definitions"
              : "No monster/NPC definition XML files found in directory";
    } else {
      result.success = true;
    }
  } else {
    parseDefinitionDocument(path, 0, visited, result);
  }

  if (result.success) {
    spdlog::info(
        "[OtCreatureXmlReader] Parsed {} creature/NPC definition(s) from {} file(s) (warnings: {})",
        result.creatures.size(), result.files_parsed, result.warnings.size());
  }
  return result;
}

CreatureXmlFileKind
OtCreatureXmlReader::classifyXmlFile(const std::filesystem::path &path) {
  std::error_code ec;
  if (path.empty()) {
    return CreatureXmlFileKind::Unknown;
  }
  if (std::filesystem::is_directory(path, ec) && !ec) {
    return CreatureXmlFileKind::CreatureDefinitions;
  }
  ec.clear();
  if (!std::filesystem::is_regular_file(path, ec) || ec) {
    return CreatureXmlFileKind::Unknown;
  }

  const XmlRootPeek peek = XmlUtils::peekRootElement(path);
  if (peek.root_name_lower == "spawns") {
    return CreatureXmlFileKind::SpawnPlacements;
  }
  if (peek.root_name_lower == "creatures" ||
      peek.root_name_lower == "monster" ||
      peek.root_name_lower == "npc") {
    return CreatureXmlFileKind::CreatureDefinitions;
  }
  if (peek.root_name_lower == "monsters" || peek.root_name_lower == "npcs") {
    return peek.has_spawn_coords
               ? CreatureXmlFileKind::SpawnPlacements
               : CreatureXmlFileKind::CreatureDefinitions;
  }
  return CreatureXmlFileKind::Unknown;
}

} // namespace MapEditor::IO
