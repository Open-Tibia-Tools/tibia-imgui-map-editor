#pragma once

#include "Domain/Outfit.h"
#include "IO/BrushXmlCommon.h"
#include "Utils/AsciiStringUtils.h"
#include <array>
#include <cstdint>
#include <format>
#include <limits>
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

inline constexpr int64_t kMinOutfitAttrValue = 0;
inline constexpr int64_t kMaxOutfitAttrValue =
    std::numeric_limits<uint16_t>::max();

struct OutfitAttrSpec {
  std::string_view primary;
  std::string_view alias;
  uint16_t Domain::Outfit::*member;
};

inline constexpr std::array<OutfitAttrSpec, 12> kTopLevelOutfitAttrs{{
    {"looktype", {}, &Domain::Outfit::lookType},
    {"lookitem", {}, &Domain::Outfit::lookItem},
    {"lookmount", {}, &Domain::Outfit::lookMount},
    {"lookaddons", "lookaddon", &Domain::Outfit::lookAddons},
    {"lookhead", {}, &Domain::Outfit::lookHead},
    {"lookbody", {}, &Domain::Outfit::lookBody},
    {"looklegs", {}, &Domain::Outfit::lookLegs},
    {"lookfeet", {}, &Domain::Outfit::lookFeet},
    {"lookmounthead", {}, &Domain::Outfit::lookMountHead},
    {"lookmountbody", {}, &Domain::Outfit::lookMountBody},
    {"lookmountlegs", {}, &Domain::Outfit::lookMountLegs},
    {"lookmountfeet", {}, &Domain::Outfit::lookMountFeet},
}};

inline constexpr std::array<OutfitAttrSpec, 11> kChildLookOutfitAttrs{{
    {"type", {}, &Domain::Outfit::lookType},
    {"addons", "addon", &Domain::Outfit::lookAddons},
    {"head", {}, &Domain::Outfit::lookHead},
    {"body", {}, &Domain::Outfit::lookBody},
    {"legs", {}, &Domain::Outfit::lookLegs},
    {"feet", {}, &Domain::Outfit::lookFeet},
    {"mount", {}, &Domain::Outfit::lookMount},
    {"mounthead", {}, &Domain::Outfit::lookMountHead},
    {"mountbody", {}, &Domain::Outfit::lookMountBody},
    {"mountlegs", {}, &Domain::Outfit::lookMountLegs},
    {"mountfeet", {}, &Domain::Outfit::lookMountFeet},
}};

[[nodiscard]] inline pugi::xml_attribute
findOutfitAttrIgnoreCase(const pugi::xml_node &node, std::string_view target,
                         std::string_view alias = {}) {
  for (const auto attr : node.attributes()) {
    if (Utils::equalsIgnoreCaseAscii(attr.name(), target) ||
        (!alias.empty() && Utils::equalsIgnoreCaseAscii(attr.name(), alias))) {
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
  if (!parsed || *parsed < kMinOutfitAttrValue ||
      *parsed > kMaxOutfitAttrValue) {
    if (warningsOut) {
      const std::string_view label =
          contextName.empty() ? std::string_view("(unnamed)") : contextName;
      warningsOut->push_back(std::format(
          "Creature '{}': invalid or out-of-range {}='{}' (valid {}..{})",
          label, attr.name(), raw, kMinOutfitAttrValue, kMaxOutfitAttrValue));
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

  for (const auto &spec : Detail::kTopLevelOutfitAttrs) {
    Detail::parseOutfitU16Field(node, spec.primary, outfit.*(spec.member), ctx,
                                warnings_out, spec.alias);
  }
  if (outfit.lookItem == 0) {
    if (Detail::findOutfitAttrIgnoreCase(node, "looktypeex", "lookex")) {
      Detail::parseOutfitU16Field(node, "looktypeex", outfit.lookItem, ctx,
                                  warnings_out, "lookex");
    }
  }

  if (options.parse_child_look_node) {
    pugi::xml_node lookNode;
    for (const pugi::xml_node child : node.children()) {
      if (child.type() == pugi::node_element &&
          Utils::equalsIgnoreCaseAscii(child.name(), "look")) {
        lookNode = child;
        break;
      }
    }
    if (lookNode) {
      for (const auto &spec : Detail::kChildLookOutfitAttrs) {
        Detail::parseOutfitU16Field(lookNode, spec.primary,
                                    outfit.*(spec.member), ctx, warnings_out,
                                    spec.alias);
      }
      if (Detail::findOutfitAttrIgnoreCase(lookNode, "item", "lookex")) {
        Detail::parseOutfitU16Field(lookNode, "item", outfit.lookItem, ctx,
                                    warnings_out, "lookex");
      } else {
        Detail::parseOutfitU16Field(lookNode, "typeex", outfit.lookItem, ctx,
                                    warnings_out);
      }
    }
  }

  return outfit;
}

} // namespace MapEditor::IO
