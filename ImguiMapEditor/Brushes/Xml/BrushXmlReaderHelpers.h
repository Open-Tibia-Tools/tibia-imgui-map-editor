#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Brushes::Xml {

template <typename TBrush, typename... Args>
inline std::pair<TBrush *, bool>
acquireBrushForMerge(Brushes::BrushRegistry &registry, const std::string &name,
                     Brushes::BrushType expectedType,
                     const pugi::xml_node &node,
                     const std::filesystem::path &sourceFile, Args &&...args) {
  if (Brushes::IBrush *existing = registry.getBrush(name);
      existing && existing->getType() != Brushes::BrushType::Placeholder) {
    if (existing->getType() != expectedType) {
      spdlog::warn(
          "[BrushXmlReader] Duplicate brush '{}' has mismatched type; keeping existing brush",
          name);
      return {nullptr, false};
    }
    auto *typed = static_cast<TBrush *>(existing);
    const auto desc = parsePreviewDescriptor(node);
    if constexpr (requires(TBrush *b, uint32_t id) { b->setLookId(id); }) {
      if (desc.kind == Brushes::BrushPreviewKind::ServerItem &&
          desc.numericId != 0) {
        typed->setLookId(desc.numericId);
      } else if (desc.kind == Brushes::BrushPreviewKind::ClientItem) {
        typed->setLookId(0);
      }
    }
    if (desc.isExplicit()) {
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

inline Brushes::GroundBrush::BorderRule
parseInlineBorderRule(const pugi::xml_node &borderNode,
                      Brushes::BrushRegistry &registry) {
  Brushes::GroundBrush::BorderRule rule;
  const auto align =
      std::string_view(borderNode.attribute("align").as_string());
  rule.outer = !equalsIgnoreCaseAscii(align, "inner");
  rule.superBorder = borderNode.attribute("super").as_bool(false);
  rule.targetName = borderNode.attribute("to").as_string();
  rule.targetNone = equalsIgnoreCaseAscii(rule.targetName, "none");
  rule.block.setGroundEquivalent(
      borderNode.attribute("ground_equivalent").as_uint(0));

  auto collectEdgeVariants = [](const Brushes::BorderBlock &block,
                                Brushes::EdgeType edge) {
    std::vector<uint32_t> variants;
    for (const auto &entry : block.getItems(edge)) {
      const uint32_t itemId = entry.first;
      if (itemId != 0 &&
          std::find(variants.begin(), variants.end(), itemId) ==
              variants.end()) {
        variants.push_back(itemId);
      }
    }
    return variants;
  };

  for (const auto borderItem : borderNode.children()) {
    if (!equalsIgnoreCaseAscii(borderItem.name(), "borderitem")) {
      continue;
    }
    const auto edge =
        Brushes::parseEdgeName(borderItem.attribute("edge").as_string());
    const auto itemId = parseItemId(borderItem);
    if (edge != Brushes::EdgeType::None && itemId != 0) {
      rule.block.addItem(edge, itemId, parseChance(borderItem));
    }
  }

  for (const auto specificNode : borderNode.children()) {
    if (!equalsIgnoreCaseAscii(specificNode.name(), "specific")) {
      continue;
    }
    Brushes::SpecificCaseBlock specificCase;
    specificCase.setKeepBorder(
        specificNode.attribute("keep_border").as_bool(false));
    bool hasInvalidCondition = false;

    for (const auto conditionsNode : specificNode.children()) {
      if (!equalsIgnoreCaseAscii(conditionsNode.name(), "conditions")) {
        continue;
      }
      for (const auto matchNode : conditionsNode.children()) {
        const auto nodeName = std::string_view(matchNode.name());
        if (equalsIgnoreCaseAscii(nodeName, "match_border")) {
          const auto borderId = matchNode.attribute("id").as_uint(0);
          const auto edge =
              Brushes::parseEdgeName(matchNode.attribute("edge").as_string());
          const auto *templateBlock = registry.getBorderTemplate(borderId);
          auto variants = (templateBlock && edge != Brushes::EdgeType::None)
                              ? collectEdgeVariants(*templateBlock, edge)
                              : std::vector<uint32_t>{};
          if (variants.empty()) {
            spdlog::warn("[BrushXmlReader] Invalid <match_border id='{}' "
                         "edge='{}'> in <specific>; discarding block",
                         borderId, matchNode.attribute("edge").as_string());
            hasInvalidCondition = true;
          } else {
            specificCase.addMatchBorderVariants(std::move(variants));
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "match_group")) {
          const auto matchGroup = matchNode.attribute("group").as_uint(0);
          const auto edge =
              Brushes::parseEdgeName(matchNode.attribute("edge").as_string());
          if (matchGroup == 0 || edge == Brushes::EdgeType::None) {
            spdlog::warn("[BrushXmlReader] Invalid <match_group group='{}' "
                         "edge='{}'> in <specific>; discarding block",
                         matchGroup, matchNode.attribute("edge").as_string());
            hasInvalidCondition = true;
          } else {
            specificCase.addMatchGroup(matchGroup, edge);
          }
        } else if (equalsIgnoreCaseAscii(nodeName, "match_item")) {
          const auto itemId = matchNode.attribute("id").as_uint(0);
          if (itemId == 0) {
            spdlog::warn("[BrushXmlReader] Invalid <match_item id='0'> in "
                         "<specific>; discarding block");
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
          const auto edge =
              Brushes::parseEdgeName(actionNode.attribute("edge").as_string());
          const auto withId = actionNode.attribute("with").as_uint(0);
          if (const auto *templateBlock = registry.getBorderTemplate(borderId);
              templateBlock && edge != Brushes::EdgeType::None && withId != 0) {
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
inline bool parseWallLikeBrush(const pugi::xml_node &node,
                               const std::string &name, uint32_t lookId,
                               const std::filesystem::path &sourceFile,
                               Brushes::BrushRegistry &registry,
                               Brushes::BrushType expectedType) {
  auto [brush, created] = acquireBrushForMerge<TBrush>(
      registry, name, expectedType, node, sourceFile, lookId, registry);
  (void)created;
  if (!brush) {
    return false;
  }

  if (hasChildIgnoreCase(node, "alternate")) {
    spdlog::debug(
        "[BrushXmlReader] Unsupported <alternate> child on wall-like brush '{}'",
        name);
  }
  if (hasChildIgnoreCase(node, "item")) {
    spdlog::debug(
        "[BrushXmlReader] Unsupported direct <item> child on wall-like brush '{}'",
        name);
  }

  for (const auto wallNode : node.children()) {
    if (!equalsIgnoreCaseAscii(wallNode.name(), "wall")) {
      continue;
    }
    const auto wallTypeStr =
        std::string_view(wallNode.attribute("type").as_string());
    const auto alignOpt = Brushes::tryParseWallType(wallTypeStr);
    if (!alignOpt.has_value()) {
      spdlog::warn("[BrushXmlReader] Skipping unknown <wall type='{}'> in wall "
                   "brush '{}'",
                   wallTypeStr, name);
      continue;
    }
    const auto align = *alignOpt;
    if (hasChildIgnoreCase(wallNode, "alternate")) {
      spdlog::warn("[BrushXmlReader] Unsupported <alternate> inside <wall "
                   "type='{}'> in wall brush '{}'",
                   wallTypeStr, name);
    }

    for (const auto childNode : wallNode.children()) {
      const auto childName = std::string_view(childNode.name());
      if (equalsIgnoreCaseAscii(childName, "item")) {
        const auto itemId = parseItemId(childNode);
        if (itemId != 0) {
          brush->addWallItem(align, itemId, parseChance(childNode));
        }
        continue;
      }
      if (!equalsIgnoreCaseAscii(childName, "door")) {
        continue;
      }

      const auto itemId = parseItemId(childNode);
      if (itemId == 0) {
        continue;
      }

      const auto typeStr =
          std::string_view(childNode.attribute("type").as_string());
      const auto openAttr = childNode.attribute("open");
      const bool hasOpenAttr = static_cast<bool>(openAttr);
      const bool explicitOpen = openAttr.as_bool(false);
      const bool isLocked = childNode.attribute("locked").as_bool(false);
      const bool hate = childNode.attribute("hate").as_bool(false);

      auto addDoor = [&](Brushes::DoorType type) {
        Brushes::DoorNode entry;
        entry.type = type;
        entry.alignment = align;
        entry.items.push_back(itemId);
        entry.isOpen = hasOpenAttr ? explicitOpen
                                   : (type == Brushes::DoorType::Window ||
                                      type == Brushes::DoorType::HatchWindow);
        entry.isLocked = isLocked;
        brush->addDoorItem(align, std::move(entry));
      };

      bool addedAny = false;
      if (equalsIgnoreCaseAscii(typeStr, "any door")) {
        addDoor(Brushes::DoorType::Normal);
        addDoor(Brushes::DoorType::NormalAlt);
        addDoor(Brushes::DoorType::Locked);
        addDoor(Brushes::DoorType::Quest);
        addDoor(Brushes::DoorType::Magic);
        addDoor(Brushes::DoorType::Archway);
        addedAny = true;
      } else if (equalsIgnoreCaseAscii(typeStr, "any window")) {
        addDoor(Brushes::DoorType::Window);
        addDoor(Brushes::DoorType::HatchWindow);
        addedAny = true;
      } else if (equalsIgnoreCaseAscii(typeStr, "any")) {
        addDoor(Brushes::DoorType::Normal);
        addDoor(Brushes::DoorType::NormalAlt);
        addDoor(Brushes::DoorType::Locked);
        addDoor(Brushes::DoorType::Quest);
        addDoor(Brushes::DoorType::Magic);
        addDoor(Brushes::DoorType::Archway);
        addDoor(Brushes::DoorType::Window);
        addDoor(Brushes::DoorType::HatchWindow);
        addedAny = true;
      } else {
        const auto doorType = Brushes::parseDoorType(typeStr);
        if (doorType != Brushes::DoorType::Undefined) {
          addDoor(doorType);
          addedAny = true;
        } else {
          spdlog::warn("[BrushXmlReader] Skipping unknown door type '{}' in "
                       "wall brush '{}'",
                       typeStr, name);
        }
      }

      if (addedAny && hate) {
        brush->addWallHateMeItem(itemId);
      }
    }
  }

  size_t redirectCount = 0;
  for (const auto friendNode : node.children()) {
    if (!equalsIgnoreCaseAscii(friendNode.name(), "friend")) {
      continue;
    }
    const auto friendName = readFriendOrEnemyRef(friendNode);
    if (friendName.empty()) {
      continue;
    }
    if (friendNode.attribute("redirect").as_bool(false)) {
      if (++redirectCount > 1) {
        spdlog::debug("[BrushXmlReader] Wall brush '{}' declares multiple "
                      "redirect targets ('{}')",
                      name, friendName);
      }
      brush->addRedirectName(friendName);
    } else {
      brush->addFriendName(friendName);
    }
  }
  return true;
}

} // namespace MapEditor::Brushes::Xml
