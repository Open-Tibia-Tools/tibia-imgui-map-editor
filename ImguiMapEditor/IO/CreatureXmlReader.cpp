#include "BrushXmlCommon.h"
#include "CreatureXmlReader.h"
#include "XmlUtils.h"
#include <spdlog/spdlog.h>

namespace MapEditor::IO {

namespace {

pugi::xml_attribute findAttrIgnoreCase(const pugi::xml_node &node,
                                       std::string_view target,
                                       std::string_view alias = {}) {
  for (const auto attr : node.attributes()) {
    if (equalsIgnoreCaseAscii(attr.name(), target) ||
        (!alias.empty() && equalsIgnoreCaseAscii(attr.name(), alias))) {
      return attr;
    }
  }
  return {};
}

} // namespace

CreatureXmlResult CreatureXmlReader::read(const std::filesystem::path &path) {
  CreatureXmlResult result;
  pugi::xml_document doc;

  pugi::xml_node rootNode =
      XmlUtils::loadXmlFile(path, "creatures", doc, result.error);
  bool rootDefaultNpc = false;
  bool rootIsMonsters = false;
  bool rootIsNpcs = false;
  if (!rootNode) {
    std::string fallbackError;
    rootNode = XmlUtils::loadXmlFile(path, "monsters", doc, fallbackError);
    if (rootNode) {
      rootIsMonsters = true;
      result.error.clear();
    } else {
      rootNode = XmlUtils::loadXmlFile(path, "npcs", doc, fallbackError);
      if (rootNode) {
        rootIsNpcs = true;
        rootDefaultNpc = true;
        result.error.clear();
      }
    }
  }
  if (!rootNode) {
    return result;
  }

  for (pugi::xml_node child : rootNode) {
    std::string nodeName = child.name();

    if (nodeName == "monsters") {
      for (pugi::xml_node monsterNode : child.children("monster")) {
        auto creature = parseCreatureNode(monsterNode, false, result.warnings);
        if (creature) {
          result.creatures.push_back(std::move(creature));
        }
      }
    } else if (nodeName == "npcs") {
      for (pugi::xml_node npcNode : child.children("npc")) {
        auto creature = parseCreatureNode(npcNode, true, result.warnings);
        if (creature) {
          result.creatures.push_back(std::move(creature));
        }
      }
    } else if (nodeName == "creature") {
      bool isNpc = rootDefaultNpc;
      if (auto typeAttr = findAttrIgnoreCase(child, "type")) {
        isNpc = equalsIgnoreCaseAscii(typeAttr.as_string(), "npc");
      }
      auto creature = parseCreatureNode(child, isNpc, result.warnings);
      if (creature) {
        result.creatures.push_back(std::move(creature));
      }
    } else if (nodeName == "npc" || (rootIsNpcs && nodeName == "creature")) {
      auto creature = parseCreatureNode(child, true, result.warnings);
      if (creature) {
        result.creatures.push_back(std::move(creature));
      }
    } else if (nodeName == "monster" || (rootIsMonsters && nodeName == "creature")) {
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

  // Log first few warnings if any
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

  pugi::xml_attribute nameAttr = findAttrIgnoreCase(node, "name");
  if (!nameAttr) {
    warnings.push_back("Creature node missing 'name' attribute");
    return nullptr;
  }

  auto creature = std::make_unique<Domain::CreatureType>();
  creature->name = nameAttr.as_string();
  creature->is_npc = isNpc;

  // Parse appearance - looktype (outfit) or lookitem
  if (auto attr = findAttrIgnoreCase(node, "looktype")) {
    creature->outfit.lookType = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookitem")) {
    creature->outfit.lookItem = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookmount")) {
    creature->outfit.lookMount = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookaddons", "lookaddon")) {
    creature->outfit.lookAddons = static_cast<uint16_t>(attr.as_uint());
  }

  // Outfit colors
  if (auto attr = findAttrIgnoreCase(node, "lookhead")) {
    creature->outfit.lookHead = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookbody")) {
    creature->outfit.lookBody = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "looklegs")) {
    creature->outfit.lookLegs = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookfeet")) {
    creature->outfit.lookFeet = static_cast<uint16_t>(attr.as_uint());
  }

  // Mount colors (optional, for full RME compatibility)
  if (auto attr = findAttrIgnoreCase(node, "lookmounthead")) {
    creature->outfit.lookMountHead = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookmountbody")) {
    creature->outfit.lookMountBody = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookmountlegs")) {
    creature->outfit.lookMountLegs = static_cast<uint16_t>(attr.as_uint());
  }
  if (auto attr = findAttrIgnoreCase(node, "lookmountfeet")) {
    creature->outfit.lookMountFeet = static_cast<uint16_t>(attr.as_uint());
  }

  // Child <look .../> element used by OTServer/Canary/TFS split XML files
  if (const pugi::xml_node lookNode = node.child("look")) {
    if (auto attr = findAttrIgnoreCase(lookNode, "type")) {
      creature->outfit.lookType = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "item", "lookex")) {
      creature->outfit.lookItem = static_cast<uint16_t>(attr.as_uint());
    } else if (auto attrEx = findAttrIgnoreCase(lookNode, "typeex")) {
      creature->outfit.lookItem = static_cast<uint16_t>(attrEx.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "addons", "addon")) {
      creature->outfit.lookAddons = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "head")) {
      creature->outfit.lookHead = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "body")) {
      creature->outfit.lookBody = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "legs")) {
      creature->outfit.lookLegs = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "feet")) {
      creature->outfit.lookFeet = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "mount")) {
      creature->outfit.lookMount = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "mounthead")) {
      creature->outfit.lookMountHead = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "mountbody")) {
      creature->outfit.lookMountBody = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "mountlegs")) {
      creature->outfit.lookMountLegs = static_cast<uint16_t>(attr.as_uint());
    }
    if (auto attr = findAttrIgnoreCase(lookNode, "mountfeet")) {
      creature->outfit.lookMountFeet = static_cast<uint16_t>(attr.as_uint());
    }
  }

  return creature;
}

} // namespace MapEditor::IO
