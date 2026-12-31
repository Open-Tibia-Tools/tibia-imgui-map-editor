#pragma once

#include "Utils/AsciiStringUtils.h"
#include <charconv>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <pugixml.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

[[nodiscard]] inline bool
hasChildIgnoreCase(const pugi::xml_node &node,
                   std::string_view childName) noexcept {
  for (const auto child : node.children()) {
    if (Utils::equalsIgnoreCaseAscii(child.name(), childName)) {
      return true;
    }
  }
  return false;
}

template <typename T>
[[nodiscard]] inline std::optional<T>
parseInteger(std::string_view text) noexcept {
  text = Utils::trimAsciiWhitespace(text);
  if (text.empty()) {
    return std::nullopt;
  }
  if (text.front() == '+') {
    text.remove_prefix(1);
    if (text.empty() || text.front() == '-' || text.front() == '+') {
      return std::nullopt;
    }
  }
  T value{};
  const auto *begin = text.data();
  const auto *end = begin + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] inline bool readBoolAttribute(const pugi::xml_node &node,
                                            const char *name,
                                            bool defaultValue = false) {
  const auto attribute = node.attribute(name);
  return attribute ? attribute.as_bool(defaultValue) : defaultValue;
}

[[nodiscard]] inline bool readBoolAttributeAlias(const pugi::xml_node &node,
                                                 const char *primary,
                                                 const char *alias,
                                                 bool defaultValue = false) {
  if (const auto primaryAttribute = node.attribute(primary)) {
    return primaryAttribute.as_bool(defaultValue);
  }
  if (const auto aliasAttribute = node.attribute(alias)) {
    return aliasAttribute.as_bool(defaultValue);
  }
  return defaultValue;
}

struct XmlRootPeek {
    std::string root_name_lower;
    bool has_spawn_coords = false;    // child element has centerx/centery
    bool has_ot_file_include = false; // child monster/npc/creature has file="..."
};

class XmlUtils {
public:
    /**
     * Loads an XML file, checks for parse errors, and retrieves the expected root node.
     */
    static pugi::xml_node loadXmlFile(
        const std::filesystem::path& path,
        const char* rootNodeName,
        pugi::xml_document& doc,
        std::string& errorOut);

    /**
     * Loads an XML file and returns the first matching root element from rootNodeNames.
     */
    static pugi::xml_node loadXmlDocument(
        const std::filesystem::path& path,
        std::initializer_list<const char*> rootNodeNames,
        pugi::xml_document& doc,
        std::string& errorOut);

    /**
     * Streaming peek of an XML file's root element tag and child markers
     * (centerx/centery spawn coords, OT file="..." includes) reading at most
     * the first 64 KiB instead of building a full DOM.
     */
    [[nodiscard]] static XmlRootPeek peekRootElement(
        const std::filesystem::path& path);

    /**
     * Collect all XML files (case-insensitive .xml extension) in a directory,
     * sorted deterministically without throwing on filesystem errors.
     */
    [[nodiscard]] static std::vector<std::filesystem::path> collectXmlFiles(
        const std::filesystem::path& folder,
        bool recursive = false);
};

} // namespace MapEditor::IO
