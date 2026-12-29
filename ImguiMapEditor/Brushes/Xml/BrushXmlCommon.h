#pragma once

#include "Brushes/Core/IBrush.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor::Brushes::Xml {

using IO::hasChildIgnoreCase;
using IO::parseInteger;
using IO::readBoolAttribute;
using IO::readBoolAttributeAlias;
using Utils::equalsIgnoreCaseAscii;
using Utils::trimAsciiWhitespace;

inline uint32_t parseChance(const pugi::xml_node &node) {
  const pugi::xml_attribute attr = node.attribute("chance");
  if (!attr) {
    return 1u;
  }
  const std::string_view raw = attr.value();
  const auto parsed = parseInteger<int64_t>(raw);
  if (!parsed) {
    spdlog::warn(
        "[BrushXmlCommon] Malformed chance '{}' on <{}>; defaulting to 1", raw,
        node.name());
    return 1u;
  }
  if (*parsed < 0) {
    return 0u;
  }
  if (*parsed > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
    return std::numeric_limits<uint32_t>::max();
  }
  return static_cast<uint32_t>(*parsed);
}

[[nodiscard]] inline uint16_t parseItemIdAttribute(const pugi::xml_node &node,
                                                   const char *attrName) {
  const pugi::xml_attribute attr = node.attribute(attrName);
  if (!attr) {
    return 0;
  }
  const std::string_view raw = attr.value();
  const auto parsed = parseInteger<int64_t>(raw);
  if (!parsed) {
    spdlog::warn("[BrushXmlCommon] Invalid {} '{}' on <{}>; ignoring", attrName,
                 raw, node.name());
    return 0;
  }
  if (*parsed < 0 || *parsed > 65535) {
    spdlog::warn("[BrushXmlCommon] Out-of-range {} '{}' on <{}> (valid "
                 "0..65535); ignoring",
                 attrName, raw, node.name());
    return 0;
  }
  return static_cast<uint16_t>(*parsed);
}

inline uint16_t parseItemId(const pugi::xml_node &node) {
  if (node.attribute("id")) {
    return parseItemIdAttribute(node, "id");
  }
  if (node.attribute("item")) {
    return parseItemIdAttribute(node, "item");
  }
  return 0;
}

struct ParsedThickness {
  int32_t numerator = 0;
  int32_t denominator = 0;
  float ratio = 0.0f;
};

inline std::optional<ParsedThickness>
parseThicknessRatio(std::string_view rawThickness) {
  const std::string_view thickness = trimAsciiWhitespace(rawThickness);
  if (thickness.empty()) {
    return std::nullopt;
  }

  if (const auto slash = thickness.find('/'); slash != std::string_view::npos) {
    const auto numerator = parseInteger<int32_t>(thickness.substr(0, slash));
    const auto denominator =
        parseInteger<int32_t>(thickness.substr(slash + 1));
    if (!numerator || !denominator || *denominator <= 0) {
      spdlog::warn("[BrushXmlCommon] Invalid thickness ratio '{}'", thickness);
      return std::nullopt;
    }

    int32_t safeNumerator = *numerator;
    if (safeNumerator < 0) {
      spdlog::warn("[BrushXmlCommon] Clamping negative thickness '{}' to 0",
                   thickness);
      safeNumerator = 0;
    }
    int32_t safeDenominator = *denominator;
    if (safeNumerator > safeDenominator) {
      spdlog::warn(
          "[BrushXmlCommon] Thickness '{}' exceeds 1.0; clamping to 1.0",
          thickness);
      safeDenominator = safeNumerator;
    }
    return ParsedThickness{
        .numerator = safeNumerator,
        .denominator = safeDenominator,
        .ratio = static_cast<float>(safeNumerator) /
                 static_cast<float>(safeDenominator),
    };
  }

  if (thickness.find('.') != std::string_view::npos) {
    std::string buf(thickness);
    char *end = nullptr;
    const float parsed = std::strtof(buf.c_str(), &end);
    if (end != buf.c_str() + buf.size() || !std::isfinite(parsed)) {
      spdlog::warn("[BrushXmlCommon] Invalid float thickness '{}'", thickness);
      return std::nullopt;
    }
    float clamped = parsed;
    if (clamped < 0.0f || clamped > 1.0f) {
      spdlog::warn("[BrushXmlCommon] Clamping thickness '{}' to [0.0, 1.0]",
                   thickness);
      clamped = std::clamp(clamped, 0.0f, 1.0f);
    }
    const auto num = static_cast<int32_t>(std::lround(clamped * 1000.0f));
    return ParsedThickness{
        .numerator = num, .denominator = 1000, .ratio = clamped};
  }

  const auto value = parseInteger<int32_t>(thickness);
  if (!value) {
    spdlog::warn("[BrushXmlCommon] Invalid thickness value '{}'", thickness);
    return std::nullopt;
  }

  int32_t clamped = *value;
  if (clamped < 0 || clamped > 100) {
    spdlog::warn("[BrushXmlCommon] Clamping thickness '{}' to [0, 100]%",
                 thickness);
    clamped = std::clamp(clamped, 0, 100);
  }
  return ParsedThickness{
      .numerator = clamped,
      .denominator = 100,
      .ratio = static_cast<float>(clamped) / 100.0f,
  };
}

inline Brushes::BrushPreviewDescriptor
parsePreviewDescriptor(const pugi::xml_node &node) {
  if (const auto attr = node.attribute("server_lookid")) {
    if (const auto serverLookId = parseInteger<uint32_t>(attr.value());
        serverLookId && *serverLookId > 0 && *serverLookId <= 0xFFFFu) {
      return Brushes::BrushPreviewDescriptor::serverItem(*serverLookId);
    }
  }
  if (const auto attr = node.attribute("lookid")) {
    if (const auto lookId = parseInteger<uint32_t>(attr.value());
        lookId && *lookId != 0) {
      return Brushes::BrushPreviewDescriptor::clientItem(*lookId);
    }
  }
  return {};
}

inline bool isCollectionSourceFile(const std::filesystem::path &sourceFile) {
  if (Utils::containsInsensitive(
          Utils::toGenericUtf8Path(sourceFile.filename()), "collection")) {
    return true;
  }

  const std::string normalizedPath = Utils::toGenericUtf8Path(sourceFile);
  return Utils::containsInsensitive(normalizedPath, "/collections/") ||
         Utils::startsWithInsensitive(normalizedPath, "collections/");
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

} // namespace MapEditor::Brushes::Xml
