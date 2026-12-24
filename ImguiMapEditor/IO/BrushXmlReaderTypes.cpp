/**
 * @file BrushXmlReaderTypes.cpp
 * @brief Type-specific brush XML parser implementations.
 */

#include "BrushXmlReader.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "IO/BrushXmlCommon.h"
#include "IO/BrushXmlReaderHelpers.h"
#include "IO/DoodadXmlHelper.h"
#include <filesystem>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor::IO {

namespace {

template <typename TBrush, typename ParseAlignFn>
void parseAlignedBrush(const pugi::xml_node &node, const std::string &name,
                       uint32_t lookId, const std::filesystem::path &sourceFile,
                       Brushes::BrushRegistry &registry,
                       Brushes::BrushType expectedType,
                       std::string_view tagName, std::string_view kindLabel,
                       ParseAlignFn &&parseAlign, size_t &loadCount) {
  auto [brush, created] = acquireBrushForMerge<TBrush>(
      registry, name, expectedType, node, sourceFile, lookId, registry);
  (void)created;
  if (!brush) {
    return;
  }
  ++loadCount;

  if (hasChildIgnoreCase(node, "alternate")) {
    spdlog::debug(
        "[BrushXmlReader] Unsupported <alternate> child on {} brush '{}'",
        kindLabel, name);
  }

  for (const auto childNode : node.children()) {
    if (!equalsIgnoreCaseAscii(childNode.name(), tagName)) {
      continue;
    }
    const auto alignStr =
        std::string_view(childNode.attribute("align").as_string());
    const auto alignOpt = parseAlign(alignStr);
    if (!alignOpt.has_value()) {
      spdlog::warn(
          "[BrushXmlReader] Skipping invalid {} align '{}' in {} brush '{}'",
          kindLabel, alignStr, kindLabel, name);
      continue;
    }
    const auto align = *alignOpt;

    bool hasItemChild = false;
    for (const auto itemNode : childNode.children()) {
      if (!equalsIgnoreCaseAscii(itemNode.name(), "item")) {
        continue;
      }
      hasItemChild = true;
      if (const auto itemId = parseItemId(itemNode); itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(itemNode));
      }
    }

    if (!hasItemChild) {
      if (const auto itemId = parseItemId(childNode); itemId != 0) {
        brush->addAlignedItem(align, itemId, parseChance(childNode));
      }
    }
  }
}

} // namespace

void BrushXmlReader::parseGroundBrush(const pugi::xml_node &node,
                                      const std::string &name, uint32_t lookId,
                                      const std::filesystem::path &sourceFile) {
  auto [brush, created] = acquireBrushForMerge<Brushes::GroundBrush>(
      *deps_.brushRegistry, name, Brushes::BrushType::Ground, node, sourceFile,
      lookId, *deps_.brushRegistry);
  if (!brush) {
    return;
  }
  ++lastLoadCount_;
  if (created || node.attribute("z-order")) {
    brush->setZOrder(node.attribute("z-order").as_int(0));
  }
  if (const auto soloAttr = node.attribute("solo_optional")) {
    brush->setSoloOptionalBorder(soloAttr.as_bool(false));
  }
  if (const auto randAttr = node.attribute("randomize")) {
    brush->setRandomize(randAttr.as_bool(true));
  }

  for (const auto itemNode : node.children()) {
    if (!equalsIgnoreCaseAscii(itemNode.name(), "item")) {
      continue;
    }
    const auto itemId = parseItemId(itemNode);
    if (itemId != 0) {
      brush->addGroundItem(itemId, parseChance(itemNode));
    }
  }

  for (const auto childNode : node.children()) {
    const auto childName = std::string_view(childNode.name());

    if (equalsIgnoreCaseAscii(childName, "border")) {
      const bool hasInlineItems = hasChildIgnoreCase(childNode, "borderitem");
      const auto idAttr = childNode.attribute("id");
      const auto geAttr = childNode.attribute("ground_equivalent");
      if (!hasInlineItems && !idAttr && !geAttr) {
        spdlog::warn("[BrushXmlReader] Skipping <border> with no id, "
                     "ground_equivalent, or borderitem in ground brush '{}'",
                     name);
        continue;
      }

      Brushes::GroundBrush::BorderRule rule =
          parseInlineBorderRule(childNode, *deps_.brushRegistry);
      if (!hasInlineItems && idAttr) {
        const auto borderId = idAttr.as_uint(0);
        if (borderId != 0) {
          const auto *templateBlock =
              deps_.brushRegistry->getBorderTemplate(borderId);
          if (!templateBlock) {
            spdlog::warn("[BrushXmlReader] Unknown border template id {} in "
                         "ground brush '{}'; skipping border rule",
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
        spdlog::warn("[BrushXmlReader] Duplicate <optional> border in ground "
                     "brush '{}'; replacing previous optional border",
                     name);
      }
      const bool soloOpt = node.attribute("solo_optional")
                               ? node.attribute("solo_optional").as_bool(false)
                               : brush->usesSoloOptionalBorder();
      const bool hasInlineItems = hasChildIgnoreCase(childNode, "borderitem");
      if (hasInlineItems) {
        auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
        rule.block.setOptional(true);
        brush->setOptionalBorder(std::move(rule.block), soloOpt);
      } else if (const auto idAttr = childNode.attribute("id")) {
        const auto borderId = idAttr.as_uint(0);
        if (borderId == 0) {
          spdlog::warn("[BrushXmlReader] Skipping <optional> with invalid "
                       "template id 0 in ground brush '{}'",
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
          spdlog::warn("[BrushXmlReader] Unknown optional border template id "
                       "{} in ground brush '{}'",
                       borderId, name);
        }
      } else if (childNode.attribute("ground_equivalent")) {
        auto rule = parseInlineBorderRule(childNode, *deps_.brushRegistry);
        rule.block.setOptional(true);
        brush->setOptionalBorder(std::move(rule.block), soloOpt);
      } else {
        spdlog::warn("[BrushXmlReader] Skipping <optional> with no id or "
                     "borderitem in ground brush '{}'",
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
                                    const std::filesystem::path &sourceFile) {
  if (parseWallLikeBrush<Brushes::WallBrush>(
          node, name, lookId, sourceFile, *deps_.brushRegistry,
          Brushes::BrushType::Wall)) {
    ++lastLoadCount_;
  }
}

void BrushXmlReader::parseWallDecorationBrush(
    const pugi::xml_node &node, const std::string &name, uint32_t lookId,
    const std::filesystem::path &sourceFile) {
  if (parseWallLikeBrush<Brushes::WallDecorationBrush>(
          node, name, lookId, sourceFile, *deps_.brushRegistry,
          Brushes::BrushType::WallDecoration)) {
    ++lastLoadCount_;
  }
}

void BrushXmlReader::parseDoodadBrush(const pugi::xml_node &node,
                                      const std::string &name, uint32_t lookId,
                                      const std::filesystem::path &sourceFile) {
  if (IO::parseDoodadBrush(node, name, lookId, sourceFile,
                           *deps_.brushRegistry)) {
    ++lastLoadCount_;
  }
}

void BrushXmlReader::parseTableBrush(const pugi::xml_node &node,
                                     const std::string &name, uint32_t lookId,
                                     const std::filesystem::path &sourceFile) {
  parseAlignedBrush<Brushes::TableBrush>(
      node, name, lookId, sourceFile, *deps_.brushRegistry,
      Brushes::BrushType::Table, "table", "table",
      [](std::string_view alignStr) {
        return Brushes::tryParseTableAlign(alignStr);
      },
      lastLoadCount_);
}

void BrushXmlReader::parseCarpetBrush(const pugi::xml_node &node,
                                      const std::string &name, uint32_t lookId,
                                      const std::filesystem::path &sourceFile) {
  parseAlignedBrush<Brushes::CarpetBrush>(
      node, name, lookId, sourceFile, *deps_.brushRegistry,
      Brushes::BrushType::Carpet, "carpet", "carpet",
      [](std::string_view alignStr) -> std::optional<Brushes::EdgeType> {
        const auto edge = Brushes::parseEdgeName(alignStr);
        if (edge == Brushes::EdgeType::None) {
          return std::nullopt;
        }
        return edge;
      },
      lastLoadCount_);
}

} // namespace MapEditor::IO
