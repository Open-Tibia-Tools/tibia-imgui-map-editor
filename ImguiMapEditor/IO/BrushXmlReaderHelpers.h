#pragma once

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
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <spdlog/spdlog.h>
#include <system_error>
#include <string_view>

namespace MapEditor::IO {

namespace fs = std::filesystem;
using namespace Brushes;


inline uint32_t parseChance(const pugi::xml_node &node) {
  int32_t chanceVal = node.attribute("chance").as_int(1);
  return static_cast<uint32_t>(std::max(0, chanceVal));
}

inline uint16_t parseItemId(const pugi::xml_node &node) {
  return static_cast<uint16_t>(
      node.attribute("id").as_uint(node.attribute("item").as_uint(0)));
}

inline std::optional<int32_t> parseInt(std::string_view text) {
  int32_t value = 0;
  const auto *begin = text.data();
  const auto *end = begin + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return value;
}

inline std::optional<float> parseThicknessValue(std::string_view thickness) {
  if (thickness.empty()) {
    return std::nullopt;
  }

  if (const auto slash = thickness.find('/'); slash != std::string_view::npos) {
    const auto numerator = parseInt(thickness.substr(0, slash));
    const auto denominator = parseInt(thickness.substr(slash + 1));
    if (!numerator || !denominator) {
      return std::nullopt;
    }

    const auto safeNumerator = std::max(0, *numerator);
    const auto safeDenominator = std::max(1, *denominator);
    return static_cast<float>(safeNumerator) /
           static_cast<float>(safeDenominator);
  }

  const auto value = parseInt(thickness);
  if (!value) {
    return std::nullopt;
  }

  if (*value <= 1) {
    return static_cast<float>(*value);
  }

  return static_cast<float>(*value) / 100.0f;
}

inline bool readBoolAttribute(const pugi::xml_node &node, const char *name,
                       bool defaultValue = false) {
  const auto attribute = node.attribute(name);
  return attribute ? attribute.as_bool(defaultValue) : defaultValue;
}

inline bool readBoolAttributeAlias(const pugi::xml_node &node, const char *primary,
                            const char *alias, bool defaultValue = false) {
  const auto primaryAttribute = node.attribute(primary);
  if (primaryAttribute) {
    return primaryAttribute.as_bool(defaultValue);
  }

  const auto aliasAttribute = node.attribute(alias);
  if (aliasAttribute) {
    return aliasAttribute.as_bool(defaultValue);
  }

  return defaultValue;
}

inline BrushPreviewDescriptor parsePreviewDescriptor(const pugi::xml_node &node) {
  if (const auto serverLookId = node.attribute("server_lookid").as_uint(0);
      serverLookId != 0) {
    return BrushPreviewDescriptor::serverItem(serverLookId);
  }

  if (const auto lookId = node.attribute("lookid").as_uint(0); lookId != 0) {
    return BrushPreviewDescriptor::clientItem(lookId);
  }

  return {};
}

inline bool isCollectionSourceFile(const fs::path &sourceFile) {
  std::string filename = sourceFile.filename().string();
  std::transform(filename.begin(), filename.end(), filename.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return filename.find("collection") != std::string::npos;
}

inline void markBrushMetadata(IBrush &brush, const fs::path &sourceFile) {
  brush.flagAsVisible();
  if (isCollectionSourceFile(sourceFile)) {
    brush.setCollection();
  }
}

inline GroundBrush::BorderRule parseInlineBorderRule(const pugi::xml_node &borderNode,
                                              BrushRegistry &registry) {
  GroundBrush::BorderRule rule;
  const auto align = std::string_view(borderNode.attribute("align").as_string());
  rule.outer = align.empty() || align == "outer";
  rule.superBorder = borderNode.attribute("super").as_bool(false);
  rule.targetName = borderNode.attribute("to").as_string();
  rule.targetNone = rule.targetName == "none";
  rule.block.setGroundEquivalent(borderNode.attribute("ground_equivalent").as_uint(0));

  for (const auto borderItem : borderNode.children("borderitem")) {
    const auto edge = parseEdgeName(borderItem.attribute("edge").as_string());
    const auto itemId = parseItemId(borderItem);
    if (edge != EdgeType::None && itemId != 0) {
      rule.block.addItem(edge, itemId, parseChance(borderItem));
    }
  }

  for (const auto specificNode : borderNode.children("specific")) {
    SpecificCaseBlock specificCase;
    specificCase.setKeepBorder(specificNode.attribute("keep_border").as_bool(false));

    for (const auto conditionsNode : specificNode.children("conditions")) {
      for (const auto matchNode : conditionsNode.children()) {
        const auto nodeName = std::string_view(matchNode.name());
        if (nodeName == "match_border") {
          const auto borderId = matchNode.attribute("id").as_uint(0);
          const auto edge = parseEdgeName(matchNode.attribute("edge").as_string());
          if (const auto *templateBlock = registry.getBorderTemplate(borderId);
              templateBlock && edge != EdgeType::None) {
            specificCase.addMatchItem(templateBlock->getPrimaryItem(edge));
          }
        } else if (nodeName == "match_group") {
          const auto matchGroup = matchNode.attribute("group").as_uint(0);
          const auto edge = parseEdgeName(matchNode.attribute("edge").as_string());
          if (matchGroup != 0 && edge != EdgeType::None) {
            specificCase.setMatchGroup(matchGroup, edge);
          }
        } else if (nodeName == "match_item") {
          specificCase.addMatchItem(matchNode.attribute("id").as_uint(0));
        }
      }
    }

    for (const auto actionsNode : specificNode.children("actions")) {
      for (const auto actionNode : actionsNode.children()) {
        const auto nodeName = std::string_view(actionNode.name());
        if (nodeName == "replace_border") {
          const auto borderId = actionNode.attribute("id").as_uint(0);
          const auto edge = parseEdgeName(actionNode.attribute("edge").as_string());
          const auto withId = actionNode.attribute("with").as_uint(0);
          if (const auto *templateBlock = registry.getBorderTemplate(borderId);
              templateBlock && edge != EdgeType::None && withId != 0) {
            specificCase.setReplaceAction(templateBlock->getPrimaryItem(edge), withId);
          }
        } else if (nodeName == "replace_item") {
          const auto toReplaceId = actionNode.attribute("id").as_uint(0);
          const auto withId = actionNode.attribute("with").as_uint(0);
          if (toReplaceId != 0 && withId != 0) {
            specificCase.setReplaceAction(toReplaceId, withId);
          }
        } else if (nodeName == "delete_borders") {
          specificCase.setDeleteAll(true);
        }
      }
    }

    if (specificCase.getRequiredMatchCount() > 0) {
      rule.block.addSpecificCase(std::move(specificCase));
    }
  }

  return rule;
}

template <typename TBrush>
inline void parseWallLikeBrush(const pugi::xml_node &node, const std::string &name,
                        uint32_t lookId, const fs::path &sourceFile,
                        BrushRegistry &registry) {
  auto brush = std::make_unique<TBrush>(name, lookId, registry);
  brush->setPreviewDescriptor(parsePreviewDescriptor(node));
  markBrushMetadata(*brush, sourceFile);

  for (const auto wallNode : node.children("wall")) {
    const auto align = parseWallType(wallNode.attribute("type").as_string());

    for (const auto itemNode : wallNode.children("item")) {
      const auto itemId = parseItemId(itemNode);
      if (itemId != 0) {
        brush->addWallItem(align, itemId, parseChance(itemNode));
      }
    }

    for (const auto doorNode : wallNode.children("door")) {
      const auto itemId = parseItemId(doorNode);
      if (itemId == 0) {
        continue;
      }

      const auto typeStr = std::string_view(doorNode.attribute("type").as_string());
      const bool isOpen = doorNode.attribute("open").as_bool(false);
      const bool isLocked = doorNode.attribute("locked").as_bool(false);
      const bool hate = doorNode.attribute("hate").as_bool(false);

      if (hate) {
        brush->addWallHateMeItem(itemId);
      }

      // Expand shortcut types into individual door entries
      auto addDoor = [&](DoorType type) {
        DoorNode entry;
        entry.type = type;
        entry.alignment = align;
        entry.items.push_back(itemId);
        entry.isOpen = isOpen;
        entry.isLocked = isLocked;
        brush->addDoorItem(align, std::move(entry));
      };

      if (typeStr == "any door") {
        addDoor(DoorType::Normal);
        addDoor(DoorType::NormalAlt);
        addDoor(DoorType::Locked);
        addDoor(DoorType::Quest);
        addDoor(DoorType::Magic);
        addDoor(DoorType::Archway);
      } else if (typeStr == "any window") {
        addDoor(DoorType::Window);
        addDoor(DoorType::HatchWindow);
      } else if (typeStr == "any") {
        addDoor(DoorType::Normal);
        addDoor(DoorType::NormalAlt);
        addDoor(DoorType::Locked);
        addDoor(DoorType::Quest);
        addDoor(DoorType::Magic);
        addDoor(DoorType::Archway);
        addDoor(DoorType::Window);
        addDoor(DoorType::HatchWindow);
      } else {
        const auto doorType = parseDoorType(typeStr);
        if (doorType != DoorType::Undefined) {
          addDoor(doorType);
        } else {
          spdlog::warn("[BrushXmlReader] Skipping unknown door type '{}' in wall brush '{}'", typeStr, name);
        }
      }
    }
  }

  for (const auto friendNode : node.children("friend")) {
    const auto name = std::string(friendNode.attribute("name").as_string());
    if (name.empty()) {
      continue;
    }
    if (friendNode.attribute("redirect").as_bool(false)) {
      brush->addRedirectName(name);
    } else {
      brush->addFriendName(name);
    }
  }

  registry.addBrush(std::move(brush));
}


} // namespace MapEditor::IO
