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
  auto [brush, created] = acquireBrushForMerge<GroundBrush>(
      *deps_.brushRegistry, name, BrushType::Ground, node, sourceFile, lookId,
      *deps_.brushRegistry);
  if (!brush) {
    return;
  }
  if (created || node.attribute("z-order")) {
    brush->setZOrder(node.attribute("z-order").as_int(0));
  }
  if (const auto soloAttr = node.attribute("solo_optional")) {
    brush->setSoloOptionalBorder(soloAttr.as_bool(false));
  }
  if (const auto randAttr = node.attribute("randomize")) {
    brush->setRandomize(randAttr.as_bool(true));
  }

  auto hasBorderItemChild = [](const pugi::xml_node &el) {
    for (const auto c : el.children()) {
      if (equalsIgnoreCaseAscii(c.name(), "borderitem")) return true;
    }
    return false;
  };

  for (const auto itemNode : node.children()) {
    if (!equalsIgnoreCaseAscii(itemNode.name(), "item")) continue;
    const auto itemId = parseItemId(itemNode);
    if (itemId != 0) {
      brush->addGroundItem(itemId, parseChance(itemNode));
    }
  }

  for (const auto childNode : node.children()) {
    const auto childName = std::string_view(childNode.name());

    if (equalsIgnoreCaseAscii(childName, "border")) {
      const bool hasInlineItems = hasBorderItemChild(childNode);
      const auto idAttr = childNode.attribute("id");
      const auto geAttr = childNode.attribute("ground_equivalent");
      if (!hasInlineItems && !idAttr && !geAttr) {
        spdlog::warn("[BrushXmlReader] Skipping <border> with no id, ground_equivalent, or borderitem in ground brush '{}'",
                     name);
        continue;
      }

      GroundBrush::BorderRule rule =
          parseInlineBorderRule(childNode, *deps_.brushRegistry);
      if (!hasInlineItems && idAttr) {
        const auto borderId = idAttr.as_uint(0);
        if (borderId != 0) {
          const auto *templateBlock =
              deps_.brushRegistry->getBorderTemplate(borderId);
          if (!templateBlock) {
            spdlog::warn("[BrushXmlReader] Unknown border template id {} in ground brush '{}'; skipping border rule",
                         borderId, name);
            continue;
          }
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
    } else if (equalsIgnoreCaseAscii(childName, "optional")) {
      if (brush->hasOptionalBorderRule()) {
        spdlog::warn("[BrushXmlReader] Duplicate <optional> border in ground brush '{}'; replacing previous optional border",
                     name);
      }
      const bool soloOpt = node.attribute("solo_optional")
                               ? node.attribute("solo_optional").as_bool(false)
                               : brush->usesSoloOptionalBorder();
      const bool hasInlineItems = hasBorderItemChild(childNode);
      if (hasInlineItems) {
        auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
        rule.block.setOptional(true);
        brush->setOptionalBorder(std::move(rule.block), soloOpt);
      } else if (const auto idAttr = childNode.attribute("id")) {
        const auto borderId = idAttr.as_uint(0);
        if (borderId == 0) {
          spdlog::warn("[BrushXmlReader] Skipping <optional> with invalid template id 0 in ground brush '{}'",
                       name);
        } else if (const auto *templateBlock =
                       deps_.brushRegistry->getBorderTemplate(borderId)) {
          auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
          auto mergedBlock = *templateBlock;
          mergedBlock.setOptional(true);
          mergedBlock.setGroundEquivalent(
              childNode.attribute("ground_equivalent")
                  .as_uint(templateBlock->getGroundEquivalent()));
          for (const auto &specificCase : rule.block.getSpecificCases()) {
            mergedBlock.addSpecificCase(specificCase);
          }
          brush->setOptionalBorder(std::move(mergedBlock), soloOpt);
        } else {
          spdlog::warn("[BrushXmlReader] Unknown optional border template id {} in ground brush '{}'",
                       borderId, name);
        }
      } else if (childNode.attribute("ground_equivalent")) {
        auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
        rule.block.setOptional(true);
        brush->setOptionalBorder(std::move(rule.block), soloOpt);
      } else {
        spdlog::warn("[BrushXmlReader] Skipping <optional> with no id or borderitem in ground brush '{}'",
                     name);
      }
    } else if (equalsIgnoreCaseAscii(childName, "friend")) {
      if (const auto ref = readFriendOrEnemyRef(childNode); !ref.empty()) {
        brush->addFriend(ref);
      }
    } else if (equalsIgnoreCaseAscii(childName, "enemy")) {
      if (const auto ref = readFriendOrEnemyRef(childNode); !ref.empty()) {
        brush->addEnemy(ref);
      }
    } else if (equalsIgnoreCaseAscii(childName, "clear_borders")) {
      brush->clearBorderRules();
    } else if (equalsIgnoreCaseAscii(childName, "clear_friends")) {
      brush->clearFriends();
    }
  }
}

void BrushXmlReader::parseWallBrush(const pugi::xml_node &node,
                                    const std::string &name, uint32_t lookId,
                                    const fs::path &sourceFile) {
  parseWallLikeBrush<WallBrush>(node, name, lookId, sourceFile,
                                *deps_.brushRegistry, BrushType::Wall);
}

void BrushXmlReader::parseWallDecorationBrush(const pugi::xml_node &node,
                                              const std::string &name,
                                              uint32_t lookId,
                                              const fs::path &sourceFile) {
  parseWallLikeBrush<WallDecorationBrush>(node, name, lookId, sourceFile,
                                          *deps_.brushRegistry,
                                          BrushType::WallDecoration);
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
  auto [brush, created] = acquireBrushForMerge<TableBrush>(
      *deps_.brushRegistry, name, BrushType::Table, node, sourceFile, lookId,
      *deps_.brushRegistry);
  (void)created;
  if (!brush) {
    return;
  }

  for (const auto tableNode : node.children("table")) {
    const auto alignOpt = tryParseTableAlign(tableNode.attribute("align").as_string());
    if (!alignOpt) {
      spdlog::warn("[BrushXmlReader] Skipping invalid table align in table brush '{}'", name);
      continue;
    }
    const auto align = *alignOpt;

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
}

void BrushXmlReader::parseCarpetBrush(const pugi::xml_node &node,
                                      const std::string &name,
                                      uint32_t lookId,
                                      const fs::path &sourceFile) {
  auto [brush, created] = acquireBrushForMerge<CarpetBrush>(
      *deps_.brushRegistry, name, BrushType::Carpet, node, sourceFile, lookId,
      *deps_.brushRegistry);
  (void)created;
  if (!brush) {
    return;
  }

  if (node.child("alternate")) {
    spdlog::debug("[BrushXmlReader] Unsupported <alternate> child on carpet brush '{}'", name);
  }

  for (const auto carpetNode : node.children("carpet")) {
    const auto align = parseEdgeName(carpetNode.attribute("align").as_string());

    if (!carpetNode.child("item")) {
      if (const auto itemId = parseItemId(carpetNode); itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(carpetNode));
      }
    }

    for (const auto itemNode : carpetNode.children("item")) {
      const auto itemId = parseItemId(itemNode);
      if (itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(itemNode));
      }
    }
  }
}

} // namespace MapEditor::IO
