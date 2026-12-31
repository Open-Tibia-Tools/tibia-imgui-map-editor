#include "CreatureXmlReader.h"

#include "IO/OutfitXmlParser.h"
#include "IO/SidecarPathUtils.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <array>
#include <spdlog/spdlog.h>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace MapEditor::IO {

std::vector<std::filesystem::path>
CreatureXmlReader::collectCandidatePaths(const std::filesystem::path &base_dir) {
  if (base_dir.empty()) {
    return {};
  }

  std::vector<std::filesystem::path> out;
  std::unordered_set<std::string> seen;
  auto tryAdd = [&](const std::filesystem::path &cand) {
    std::error_code ec;
    if (cand.empty() || !std::filesystem::is_regular_file(cand, ec) || ec) {
      return;
    }
    const std::string key = Utils::pathComparisonKey(cand);
    if (seen.insert(key).second) {
      out.push_back(cand);
    }
  };

  // (a) Modular <materials><creatures><include .../></creatures></materials>
  const std::filesystem::path manifest_path = base_dir / "materials.xml";
  std::error_code ec;
  if (std::filesystem::is_regular_file(manifest_path, ec) && !ec) {
    pugi::xml_document doc;
    std::string err;
    if (const pugi::xml_node root =
            XmlUtils::loadXmlFile(manifest_path, "materials", doc, err)) {
      for (const pugi::xml_node child : root.children()) {
        if (child.type() != pugi::node_element ||
            !Utils::equalsIgnoreCaseAscii(child.name(), "creatures")) {
          continue;
        }
        for (const pugi::xml_node inc : child.children()) {
          if (inc.type() != pugi::node_element ||
              !Utils::equalsIgnoreCaseAscii(inc.name(), "include")) {
            continue;
          }
          const std::string_view file_sv = inc.attribute("file").as_string();
          if (!file_sv.empty()) {
            if (isSafeSidecarPath(file_sv)) {
              tryAdd(base_dir / Utils::toUtf8Path(file_sv));
            }
            continue;
          }
          const std::string_view folder_sv =
              inc.attribute("folder").as_string();
          if (!folder_sv.empty() && isSafeSidecarPath(folder_sv)) {
            const bool recursive = inc.attribute("subfolders").as_bool(false);
            for (const auto &xml_file : XmlUtils::collectXmlFiles(
                     base_dir / Utils::toUtf8Path(folder_sv), recursive)) {
              tryAdd(xml_file);
            }
          }
        }
      }
    }
  }

  // (b) Standalone root creature catalog files (never wildcard-scan root *.xml
  //     to avoid spawn/house/zone sidecars such as world-monster.xml).
  constexpr std::array<std::string_view, 3> kRootCreatureFiles = {
      "creatures.xml",
      "monsters.xml",
      "npcs.xml",
  };
  for (const std::string_view name : kRootCreatureFiles) {
    tryAdd(base_dir / Utils::toUtf8Path(name));
  }

  // (c) All *.xml files recursively under base_dir/creatures/.
  for (const auto &xml_file :
       XmlUtils::collectXmlFiles(base_dir / "creatures", true)) {
    tryAdd(xml_file);
  }

  return out;
}

CreatureXmlResult CreatureXmlReader::read(const std::filesystem::path &path) {
  CreatureXmlResult result;
  pugi::xml_document doc;

  const pugi::xml_node rootNode = XmlUtils::loadXmlDocument(
      path, {"creatures", "monsters", "npcs"}, doc, result.error);
  if (!rootNode) {
    return result;
  }

  const bool rootDefaultNpc =
      Utils::equalsIgnoreCaseAscii(rootNode.name(), "npcs");

  for (pugi::xml_node child : rootNode.children()) {
    if (child.type() != pugi::node_element) {
      continue;
    }
    const std::string_view nodeName = child.name();

    if (Utils::equalsIgnoreCaseAscii(nodeName, "monsters")) {
      for (pugi::xml_node monsterNode : child.children()) {
        if (monsterNode.type() != pugi::node_element ||
            !Utils::equalsIgnoreCaseAscii(monsterNode.name(), "monster")) {
          continue;
        }
        auto creature = parseCreatureNode(monsterNode, false, result.warnings);
        if (creature) {
          result.creatures.push_back(std::move(creature));
        }
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "npcs")) {
      for (pugi::xml_node npcNode : child.children()) {
        if (npcNode.type() != pugi::node_element ||
            !Utils::equalsIgnoreCaseAscii(npcNode.name(), "npc")) {
          continue;
        }
        auto creature = parseCreatureNode(npcNode, true, result.warnings);
        if (creature) {
          result.creatures.push_back(std::move(creature));
        }
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "creature")) {
      bool isNpc = rootDefaultNpc;
      if (auto typeAttr = Detail::findOutfitAttrIgnoreCase(child, "type")) {
        isNpc = Utils::equalsIgnoreCaseAscii(typeAttr.as_string(), "npc");
      }
      auto creature = parseCreatureNode(child, isNpc, result.warnings);
      if (creature) {
        result.creatures.push_back(std::move(creature));
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "npc")) {
      auto creature = parseCreatureNode(child, true, result.warnings);
      if (creature) {
        result.creatures.push_back(std::move(creature));
      }
    } else if (Utils::equalsIgnoreCaseAscii(nodeName, "monster")) {
      auto creature = parseCreatureNode(child, false, result.warnings);
      if (creature) {
        result.creatures.push_back(std::move(creature));
      }
    }
  }

  result.success = true;
  spdlog::info(
      "[CreatureXmlReader] Loaded {} creatures from XML (warnings: {})",
      result.creatures.size(), result.warnings.size());

  for (size_t i = 0; i < std::min(result.warnings.size(), size_t(5)); ++i) {
    spdlog::warn("[CreatureXmlReader] {}", result.warnings[i]);
  }
  if (result.warnings.size() > 5) {
    spdlog::warn("[CreatureXmlReader] ... and {} more warnings",
                 result.warnings.size() - 5);
  }

  return result;
}

std::unique_ptr<Domain::CreatureType>
CreatureXmlReader::parseCreatureNode(const pugi::xml_node &node, bool isNpc,
                                     std::vector<std::string> &warnings) {
  const pugi::xml_attribute nameAttr =
      Detail::findOutfitAttrIgnoreCase(node, "name");
  if (!nameAttr) {
    warnings.push_back("Creature node missing 'name' attribute");
    return nullptr;
  }

  auto creature = std::make_unique<Domain::CreatureType>();
  creature->name = nameAttr.as_string();
  creature->is_npc = isNpc;
  creature->outfit = parseOutfitXml(
      node,
      OutfitXmlParseOptions{
          .context_name = creature->name,
          .parse_child_look_node = true,
      },
      &warnings);
  return creature;
}

} // namespace MapEditor::IO
