#include "CreatureXmlReader.h"

#include "IO/OutfitXmlParser.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor::IO {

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
