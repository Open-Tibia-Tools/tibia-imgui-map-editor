#pragma once

#include "Brushes/Core/IBrush.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <pugixml.hpp>
#include <string>
#include <string_view>
#include <system_error>

namespace MapEditor::IO {

inline bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

inline uint32_t parseChance(const pugi::xml_node &node) {
  const int32_t chanceVal = node.attribute("chance").as_int(1);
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

inline bool readBoolAttributeAlias(const pugi::xml_node &node,
                                   const char *primary, const char *alias,
                                   bool defaultValue = false) {
  if (const auto primaryAttribute = node.attribute(primary)) {
    return primaryAttribute.as_bool(defaultValue);
  }
  if (const auto aliasAttribute = node.attribute(alias)) {
    return aliasAttribute.as_bool(defaultValue);
  }
  return defaultValue;
}

inline Brushes::BrushPreviewDescriptor
parsePreviewDescriptor(const pugi::xml_node &node) {
  if (const auto serverLookId = node.attribute("server_lookid").as_uint(0);
      serverLookId != 0) {
    return Brushes::BrushPreviewDescriptor::serverItem(serverLookId);
  }
  if (const auto lookId = node.attribute("lookid").as_uint(0); lookId != 0) {
    return Brushes::BrushPreviewDescriptor::clientItem(lookId);
  }
  return {};
}

inline bool isCollectionSourceFile(const std::filesystem::path &sourceFile) {
  std::string filename = sourceFile.filename().string();
  std::transform(filename.begin(), filename.end(), filename.begin(),
                 [](unsigned char ch) {
                   return static_cast<char>(std::tolower(ch));
                 });
  if (filename.find("collection") != std::string::npos) {
    return true;
  }

  std::string normalizedPath = sourceFile.generic_string();
  std::transform(normalizedPath.begin(), normalizedPath.end(),
                 normalizedPath.begin(), [](unsigned char ch) {
                   return static_cast<char>(std::tolower(ch));
                 });
  return normalizedPath.find("/collections/") != std::string::npos ||
         normalizedPath.starts_with("collections/");
}

inline void markBrushMetadata(Brushes::IBrush &brush,
                              const std::filesystem::path &sourceFile) {
  brush.flagAsVisible();
  if (isCollectionSourceFile(sourceFile)) {
    brush.setCollection();
  }
}

inline std::string readFriendOrEnemyRef(const pugi::xml_node &node) {
  std::string value = node.attribute("name").as_string();
  if (value.empty()) {
    value = node.attribute("id").as_string();
  }
  return value;
}

} // namespace MapEditor::IO
