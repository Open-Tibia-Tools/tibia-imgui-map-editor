#pragma once

#include "Domain/Outfit.h"
#include "IO/BrushXmlCommon.h"
#include "Utils/AsciiStringUtils.h"
#include <cstdint>
#include <format>
#include <pugixml.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

struct OutfitXmlParseOptions {
  std::string_view context_name;
  bool parse_child_look_node = true;
};

namespace Detail {

[[nodiscard]] inline pugi::xml_attribute
findOutfitAttrIgnoreCase(const pugi::xml_node &node, std::string_view target,
                         std::string_view alias = {}) {
  for (const auto attr : node.attributes()) {
    if (Utils::equalsInsensitive(attr.name(), target) ||
        (!alias.empty() && Utils::equalsInsensitive(attr.name(), alias))) {
      return attr;
    }
  }
  return {};
}

inline void parseOutfitU16Field(const pugi::xml_node &node,
                                std::string_view target, uint16_t &dest,
                                std::string_view contextName,
                                std::vector<std::string> *warningsOut,
                                std::string_view alias = {}) {
  const auto attr = findOutfitAttrIgnoreCase(node, target, alias);
  if (!attr) {
    return;
  }
  const std::string_view raw = attr.value();
  const auto parsed = parseInteger<int64_t>(raw);
  if (!parsed || *parsed < 0 || *parsed > 65535) {
    if (warningsOut) {
      const std::string_view label =
          contextName.empty() ? std::string_view("(unnamed)") : contextName;
      warningsOut->push_back(std::format(
          "Creature '{}': invalid or out-of-range {}='{}' (valid 0..65535)",
          label, attr.name(), raw));
    }
    return;
  }
  dest = static_cast<uint16_t>(*parsed);
}

} // namespace Detail

/**
 * Parse RME/OTServer outfit attributes from a creature XML node (top-level
 * look* attributes and optional child <look .../> element) with strict
 * [0, 65535] integer validation.
 */
[[nodiscard]] inline Domain::Outfit
parseOutfitXml(const pugi::xml_node &node,
               const OutfitXmlParseOptions &options = {},
               std::vector<std::string> *warnings_out = nullptr) {
  Domain::Outfit outfit;
  const std::string_view ctx = options.context_name;

  Detail::parseOutfitU16Field(node, "looktype", outfit.lookType, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookitem", outfit.lookItem, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookmount", outfit.lookMount, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookaddons", outfit.lookAddons, ctx,
                              warnings_out, "lookaddon");

  Detail::parseOutfitU16Field(node, "lookhead", outfit.lookHead, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookbody", outfit.lookBody, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "looklegs", outfit.lookLegs, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookfeet", outfit.lookFeet, ctx,
                              warnings_out);

  Detail::parseOutfitU16Field(node, "lookmounthead", outfit.lookMountHead, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookmountbody", outfit.lookMountBody, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookmountlegs", outfit.lookMountLegs, ctx,
                              warnings_out);
  Detail::parseOutfitU16Field(node, "lookmountfeet", outfit.lookMountFeet, ctx,
                              warnings_out);

  if (options.parse_child_look_node) {
    if (const pugi::xml_node lookNode = node.child("look")) {
      Detail::parseOutfitU16Field(lookNode, "type", outfit.lookType, ctx,
                                  warnings_out);
      if (Detail::findOutfitAttrIgnoreCase(lookNode, "item", "lookex")) {
        Detail::parseOutfitU16Field(lookNode, "item", outfit.lookItem, ctx,
                                    warnings_out, "lookex");
      } else {
        Detail::parseOutfitU16Field(lookNode, "typeex", outfit.lookItem, ctx,
                                    warnings_out);
      }
      Detail::parseOutfitU16Field(lookNode, "addons", outfit.lookAddons, ctx,
                                  warnings_out, "addon");
      Detail::parseOutfitU16Field(lookNode, "head", outfit.lookHead, ctx,
                                  warnings_out);
      Detail::parseOutfitU16Field(lookNode, "body", outfit.lookBody, ctx,
                                  warnings_out);
      Detail::parseOutfitU16Field(lookNode, "legs", outfit.lookLegs, ctx,
                                  warnings_out);
      Detail::parseOutfitU16Field(lookNode, "feet", outfit.lookFeet, ctx,
                                  warnings_out);
      Detail::parseOutfitU16Field(lookNode, "mount", outfit.lookMount, ctx,
                                  warnings_out);
      Detail::parseOutfitU16Field(lookNode, "mounthead", outfit.lookMountHead,
                                  ctx, warnings_out);
      Detail::parseOutfitU16Field(lookNode, "mountbody", outfit.lookMountBody,
                                  ctx, warnings_out);
      Detail::parseOutfitU16Field(lookNode, "mountlegs", outfit.lookMountLegs,
                                  ctx, warnings_out);
      Detail::parseOutfitU16Field(lookNode, "mountfeet", outfit.lookMountFeet,
                                  ctx, warnings_out);
    }
  }

  return outfit;
}

} // namespace MapEditor::IO
