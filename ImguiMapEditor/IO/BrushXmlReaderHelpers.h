#pragma once

#include "BrushXmlCommon.h"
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

template <typename TBrush, typename... Args>
inline std::pair<TBrush *, bool>
acquireBrushForMerge(BrushRegistry &registry, const std::string &name,
                     BrushType expectedType, const pugi::xml_node &node,
                     const fs::path &sourceFile, Args &&...args) {
  if (IBrush *existing = registry.getBrush(name);
      existing && existing->getType() != BrushType::Placeholder) {
    if (existing->getType() != expectedType) {
      spdlog::warn(
          "[BrushXmlReader] Duplicate brush '{}' has mismatched type; keeping existing brush",
          name);
      return {nullptr, false};
    }
    auto *typed = static_cast<TBrush *>(existing);
    if constexpr (requires(TBrush *b, uint32_t id) { b->setLookId(id); }) {
      if (const auto serverLookId = node.attribute("server_lookid").as_uint(0);
          serverLookId != 0) {
        typed->setLookId(serverLookId);
      }
    }
    if (const auto desc = parsePreviewDescriptor(node); desc.isExplicit()) {
      typed->setPreviewDescriptor(desc);
    }
    markBrushMetadata(*typed, sourceFile);
    return {typed, false};
  }

  auto created = std::make_unique<TBrush>(name, std::forward<Args>(args)...);
  TBrush *ptr = created.get();
  if (const auto desc = parsePreviewDescriptor(node); desc.isExplicit()) {
    ptr->setPreviewDescriptor(desc);
  }
  markBrushMetadata(*ptr, sourceFile);
  registry.addBrush(std::move(created));
  return {ptr, true};
}

inline GroundBrush::BorderRule parseInlineBorderRule(const pugi::xml_node &borderNode,
                                              BrushRegistry &registry) {
  GroundBrush::BorderRule rule;
  const auto align = std::string_view(borderNode.attribute("align").as_string());
  rule.outer = !equalsIgnoreCaseAscii(align, "inner");
  rule.superBorder = borderNode.attribute("super").as_bool(false);
  rule.targetName = borderNode.attribute("to").as_string();
  rule.targetNone = equalsIgnoreCaseAscii(rule.targetName, "none");
  rule.block.setGroundEquivalent(borderNode.attribute("ground_equivalent").as_uint(0));

  auto collectEdgeVariants = [](const BorderBlock &block, EdgeType edge) {
    std::vector<uint32_t> variants;
    for (const auto &entry : block.getItems(edge)) {
      const uint32_t itemId = entry.first;
      if (itemId != 0 &&
          std::find(variants.begin(), variants.end(), itemId) == variants.end()) {
        variants.push_back(itemId);
      }
    }
    return variants;
  };

  for (const auto borderItem : borderNode.children()) {
    if (!equalsIgnoreCaseAscii(borderItem.name(), "borderitem")) {
      continue;
    }
    const auto edge = parseEdgeName(borderItem.attribute("edge").as_string());
    const auto itemId = parseItemId(borderItem);
    if (edge != EdgeType::None && itemId != 0) {
      rule.block.addItem(edge, itemId, parseChance(borderItem));
    }
  }

  for (const auto specificNode : borderNode.children()) {
    if (!equalsIgnoreCaseAscii(specificNode.name(), "specific")) {
      continue;
    }
    SpecificCaseBlock specificCase;
    specificCase.setKeepBorder(specificNode.attribute("keep_border").as_bool(false));
    bool hasInvalidCondition = false;

    for (const auto conditionsNode : specificNode.children()) {
      if (!equalsIgnoreCaseAscii(conditionsNode.name(), "conditions")) {
        continue;
      }
      for (const auto matchNode : conditionsNode.children()) {
        const auto nodeName = std::string_view(matchNode.name());
        if (equalsIgnoreCaseAscii(nodeName, "match_border")) {
          const auto borderId = matchNode.attribute("id").as_uint(0);
          const auto edge = parseEdgeName(matchNode.attribute("edge").as_string());
          const auto *templateBlock = registry.getBorderTemplate(borderId);
          auto variants = (templateBlock && edge != EdgeType::None)
                              ? collectEdgeVariants(*templateBlock, edge)
                              : std::vector<uint32_t>{};
          if (variants.empty()) {
            spdlog::warn("[BrushXmlReader] Invalid <match_border id='{}' edge='{}'> in <specific>; discarding block",
                         borderId, matchNode.attribute("edge").as_string());
            hasInvalidCondition = true;
          } else {
            specificCase.addMatchBorderVariants(std::move(variants));
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "match_group")) {
          const auto matchGroup = matchNode.attribute("group").as_uint(0);
          const auto edge = parseEdgeName(matchNode.attribute("edge").as_string());
          if (matchGroup == 0 || edge == EdgeType::None) {
            spdlog::warn("[BrushXmlReader] Invalid <match_group group='{}' edge='{}'> in <specific>; discarding block",
                         matchGroup, matchNode.attribute("edge").as_string());
            hasInvalidCondition = true;
          } else {
            specificCase.addMatchGroup(matchGroup, edge);
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "match_item")) {
          const auto itemId = matchNode.attribute("id").as_uint(0);
          if (itemId == 0) {
            spdlog::warn("[BrushXmlReader] Invalid <match_item id='0'> in <specific>; discarding block");
            hasInvalidCondition = true;
          } else {
            specificCase.addMatchItem(itemId);
          }
        }
      }
    }

    for (const auto actionsNode : specificNode.children()) {
      if (!equalsIgnoreCaseAscii(actionsNode.name(), "actions")) {
        continue;
      }
      for (const auto actionNode : actionsNode.children()) {
        const auto nodeName = std::string_view(actionNode.name());
        if (equalsIgnoreCaseAscii(nodeName, "replace_border")) {
          const auto borderId = actionNode.attribute("id").as_uint(0);
          const auto edge = parseEdgeName(actionNode.attribute("edge").as_string());
          const auto withId = actionNode.attribute("with").as_uint(0);
          if (const auto *templateBlock = registry.getBorderTemplate(borderId);
              templateBlock && edge != EdgeType::None && withId != 0) {
            specificCase.addReplaceBorderAction(
                collectEdgeVariants(*templateBlock, edge), withId);
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "replace_item")) {
          const auto toReplaceId = actionNode.attribute("id").as_uint(0);
          const auto withId = actionNode.attribute("with").as_uint(0);
          if (toReplaceId != 0 && withId != 0) {
            specificCase.addReplaceAction(toReplaceId, withId);
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "delete_borders")) {
          specificCase.setDeleteAll(true);
        }
      }
    }

    if (!hasInvalidCondition && specificCase.getRequiredMatchCount() > 0) {
      rule.block.addSpecificCase(std::move(specificCase));
    }
  }

  return rule;
}

template <typename TBrush>
inline void parseWallLikeBrush(const pugi::xml_node &node, const std::string &name,
                        uint32_t lookId, const fs::path &sourceFile,
                        BrushRegistry &registry, BrushType expectedType) {
  auto [brush, created] =
      acquireBrushForMerge<TBrush>(registry, name, expectedType, node,
                                   sourceFile, lookId, registry);
  (void)created;
  if (!brush) {
    return;
  }

  if (node.child("alternate")) {
    spdlog::debug("[BrushXmlReader] Unsupported <alternate> child on wall-like brush '{}'", name);
  }
  if (node.child("item")) {
    spdlog::debug("[BrushXmlReader] Unsupported direct <item> child on wall-like brush '{}'", name);
  }

  for (const auto wallNode : node.children("wall")) {
    const auto wallTypeStr =
        std::string_view(wallNode.attribute("type").as_string());
    const auto alignOpt = tryParseWallType(wallTypeStr);
    if (!alignOpt.has_value()) {
      spdlog::warn(
          "[BrushXmlReader] Skipping unknown <wall type='{}'> in wall brush '{}'",
          wallTypeStr, name);
      continue;
    }
    const auto align = *alignOpt;
    if (wallNode.child("alternate")) {
      spdlog::warn(
          "[BrushXmlReader] Unsupported <alternate> inside <wall type='{}'> in wall brush '{}'",
          wallTypeStr, name);
    }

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
      const auto openAttr = doorNode.attribute("open");
      const bool hasOpenAttr = static_cast<bool>(openAttr);
      const bool explicitOpen = openAttr.as_bool(false);
      const bool isLocked = doorNode.attribute("locked").as_bool(false);
      const bool hate = doorNode.attribute("hate").as_bool(false);

      // Expand shortcut types into individual door entries
      auto addDoor = [&](DoorType type) {
        DoorNode entry;
        entry.type = type;
        entry.alignment = align;
        entry.items.push_back(itemId);
        entry.isOpen =
            hasOpenAttr ? explicitOpen
                        : (type == DoorType::Window ||
                           type == DoorType::HatchWindow);
        entry.isLocked = isLocked;
        brush->addDoorItem(align, std::move(entry));
      };

      bool addedAny = false;
      if (typeStr == "any door") {
        addDoor(DoorType::Normal);
        addDoor(DoorType::NormalAlt);
        addDoor(DoorType::Locked);
        addDoor(DoorType::Quest);
        addDoor(DoorType::Magic);
        addDoor(DoorType::Archway);
        addedAny = true;
      } else if (typeStr == "any window") {
        addDoor(DoorType::Window);
        addDoor(DoorType::HatchWindow);
        addedAny = true;
      } else if (typeStr == "any") {
        addDoor(DoorType::Normal);
        addDoor(DoorType::NormalAlt);
        addDoor(DoorType::Locked);
        addDoor(DoorType::Quest);
        addDoor(DoorType::Magic);
        addDoor(DoorType::Archway);
        addDoor(DoorType::Window);
        addDoor(DoorType::HatchWindow);
        addedAny = true;
      } else {
        const auto doorType = parseDoorType(typeStr);
        if (doorType != DoorType::Undefined) {
          addDoor(doorType);
          addedAny = true;
        } else {
          spdlog::warn("[BrushXmlReader] Skipping unknown door type '{}' in wall brush '{}'", typeStr, name);
        }
      }

      if (addedAny && hate) {
        brush->addWallHateMeItem(itemId);
      }
    }
  }

  size_t redirectCount = 0;
  for (const auto friendNode : node.children("friend")) {
    const auto friendName = readFriendOrEnemyRef(friendNode);
    if (friendName.empty()) {
      continue;
    }
    if (friendNode.attribute("redirect").as_bool(false)) {
      if (++redirectCount > 1) {
        spdlog::debug("[BrushXmlReader] Wall brush '{}' declares multiple redirect targets ('{}')",
                      name, friendName);
      }
      brush->addRedirectName(friendName);
    } else {
      brush->addFriendName(friendName);
    }
  }
}


} // namespace MapEditor::IO
