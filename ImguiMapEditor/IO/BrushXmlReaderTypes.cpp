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

void BrushXmlReader::parseGroundBrush(const pugi::xml_node &node,
                                      const std::string &name,
                                      uint32_t lookId,
                                      const fs::path &sourceFile) {
  auto brush =
      std::make_unique<GroundBrush>(name, lookId, *deps_.brushRegistry);
  brush->setPreviewDescriptor(parsePreviewDescriptor(node));
  markBrushMetadata(*brush, sourceFile);
  brush->setZOrder(node.attribute("z-order").as_int(0));

  for (const auto itemNode : node.children("item")) {
    const auto itemId = parseItemId(itemNode);
    if (itemId != 0) {
      brush->addGroundItem(itemId, parseChance(itemNode));
    }
  }

  for (const auto childNode : node.children()) {
    const auto childName = std::string_view(childNode.name());

    if (childName == "border") {
      GroundBrush::BorderRule rule =
          parseInlineBorderRule(childNode, *deps_.brushRegistry);
      if (!childNode.child("borderitem")) {
        const auto borderId = childNode.attribute("id").as_uint(0);
        if (const auto *templateBlock =
                deps_.brushRegistry->getBorderTemplate(borderId)) {
          auto mergedBlock = *templateBlock;
          mergedBlock.setGroundEquivalent(
              childNode.attribute("ground_equivalent")
                  .as_uint(templateBlock->getGroundEquivalent()));
          for (const auto &specificCase : rule.block.getSpecificCases()) {
            mergedBlock.addSpecificCase(specificCase);
          }
          rule.block = std::move(mergedBlock);
        }
      }
      brush->addBorderRule(std::move(rule));
    } else if (childName == "optional") {
      if (childNode.attribute("ground_equivalent") || childNode.child("borderitem")) {
        auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
        brush->setOptionalBorder(std::move(rule.block),
                                 node.attribute("solo_optional").as_bool(false));
      } else if (const auto borderId = childNode.attribute("id").as_uint(0);
                 const auto *templateBlock =
                     deps_.brushRegistry->getBorderTemplate(borderId)) {
        brush->setOptionalBorder(*templateBlock,
                                  node.attribute("solo_optional").as_bool(false));
      }
    } else if (childName == "friend") {
      brush->addFriend(childNode.attribute("name").as_string());
    } else if (childName == "enemy") {
      brush->addEnemy(childNode.attribute("name").as_string());
    } else if (childName == "clear_borders") {
      brush->clearBorderRules();
    } else if (childName == "clear_friends") {
      brush->clearFriends();
    }
  }

  deps_.brushRegistry->addBrush(std::move(brush));
}

void BrushXmlReader::parseWallBrush(const pugi::xml_node &node,
                                    const std::string &name, uint32_t lookId,
                                    const fs::path &sourceFile) {
  parseWallLikeBrush<WallBrush>(node, name, lookId, sourceFile,
                                *deps_.brushRegistry);
}

void BrushXmlReader::parseWallDecorationBrush(const pugi::xml_node &node,
                                              const std::string &name,
                                              uint32_t lookId,
                                              const fs::path &sourceFile) {
  parseWallLikeBrush<WallDecorationBrush>(node, name, lookId, sourceFile,
                                          *deps_.brushRegistry);
}

void BrushXmlReader::parseDoodadBrush(const pugi::xml_node &node,
                                      const std::string &name,
                                      uint32_t lookId,
                                      const fs::path &sourceFile) {
  IO::parseDoodadBrush(node, name, lookId, sourceFile, *deps_.brushRegistry);
}

void BrushXmlReader::parseTableBrush(const pugi::xml_node &node,
                                     const std::string &name, uint32_t lookId,
                                     const fs::path &sourceFile) {
  auto brush =
      std::make_unique<TableBrush>(name, lookId, *deps_.brushRegistry);
  brush->setPreviewDescriptor(parsePreviewDescriptor(node));
  markBrushMetadata(*brush, sourceFile);

  for (const auto tableNode : node.children("table")) {
    const auto align = parseTableAlign(tableNode.attribute("align").as_string());

    if (const auto itemId = parseItemId(tableNode); itemId != 0) {
      brush->addAlignedItem(align, itemId, parseChance(tableNode));
    }

    for (const auto itemNode : tableNode.children("item")) {
      const auto itemId = parseItemId(itemNode);
      if (itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(itemNode));
      }
    }
  }

  deps_.brushRegistry->addBrush(std::move(brush));
}

void BrushXmlReader::parseCarpetBrush(const pugi::xml_node &node,
                                      const std::string &name,
                                      uint32_t lookId,
                                      const fs::path &sourceFile) {
  auto brush =
      std::make_unique<CarpetBrush>(name, lookId, *deps_.brushRegistry);
  brush->setPreviewDescriptor(parsePreviewDescriptor(node));
  markBrushMetadata(*brush, sourceFile);

  for (const auto carpetNode : node.children("carpet")) {
    const auto align = parseEdgeName(carpetNode.attribute("align").as_string());

    if (const auto itemId = parseItemId(carpetNode); itemId != 0) {
      brush->addAlignedItem(align, itemId, parseChance(carpetNode));
    }

    for (const auto itemNode : carpetNode.children("item")) {
      const auto itemId = parseItemId(itemNode);
      if (itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(itemNode));
      }
    }
  }

  deps_.brushRegistry->addBrush(std::move(brush));
}

} // namespace MapEditor::IO
