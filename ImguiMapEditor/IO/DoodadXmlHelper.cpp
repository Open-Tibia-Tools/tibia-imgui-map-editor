#include "DoodadXmlHelper.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "IO/BrushXmlCommon.h"
#include "IO/BrushXmlReader.h"
#include <algorithm>
#include <cctype>
#include <functional>
#include <optional>
#include <spdlog/spdlog.h>

namespace MapEditor::IO {

namespace {

bool isValidInteger(std::string_view text) {
  text = trimAsciiWhitespace(text);
  if (text.empty()) {
    return false;
  }
  size_t start = 0;
  if (text[0] == '-' || text[0] == '+') {
    start = 1;
    if (text.size() == 1) {
      return false;
    }
  }
  for (size_t i = start; i < text.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(text[i]))) {
      return false;
    }
  }
  return true;
}

std::optional<int32_t> parseChanceAttribute(const pugi::xml_node &node,
                                            const std::string &brushName) {
  const auto attr = node.attribute("chance");
  if (!attr || !isValidInteger(attr.value())) {
    return std::nullopt;
  }
  int32_t chanceVal = attr.as_int(1);
  if (chanceVal < 0) {
    spdlog::warn(
        "[DoodadXmlHelper] Negative chance '{}' on '{}' clamped to 0",
        chanceVal, brushName);
    chanceVal = 0;
  }
  return chanceVal;
}

std::optional<uint16_t> parseOptionalSubtype(const pugi::xml_node &itemNode,
                                             const std::string &brushName) {
  pugi::xml_attribute attr = itemNode.attribute("subtype");
  const char *attrName = "subtype";
  if (!attr) {
    attr = itemNode.attribute("count");
    attrName = "count";
  }
  if (!attr) {
    return std::nullopt;
  }
  const auto parsed = parseInt(trimAsciiWhitespace(attr.value()));
  if (!parsed || *parsed < 0) {
    spdlog::warn(
        "[DoodadXmlHelper] Invalid {} '{}' on item under '{}'; using item default",
        attrName, attr.value(), brushName);
    return std::nullopt;
  }
  return static_cast<uint16_t>(std::clamp(*parsed, 0, 65535));
}

bool parseCompositeTile(const pugi::xml_node &tileNode,
                        Brushes::CompositeItem::TileOffset &offset) {
  const auto xAttr = tileNode.attribute("x");
  const auto yAttr = tileNode.attribute("y");
  const auto zAttr = tileNode.attribute("z");

  if (!xAttr || !yAttr) {
    return false;
  }
  if (!isValidInteger(xAttr.value()) || !isValidInteger(yAttr.value())) {
    return false;
  }
  if (zAttr && !isValidInteger(zAttr.value())) {
    return false;
  }

  const int32_t dx = xAttr.as_int();
  const int32_t dy = yAttr.as_int();
  const int32_t dz = zAttr ? zAttr.as_int() : 0;

  if (dx < -32 || dx > 32 || dy < -32 || dy > 32 || dz < -15 || dz > 15) {
    return false;
  }

  offset.dx = dx;
  offset.dy = dy;
  offset.dz = dz;
  return true;
}

Brushes::CompositeItem parseCompositeNode(const pugi::xml_node &compositeNode,
                                          const std::string &brushName) {
  Brushes::CompositeItem composite;
  for (const auto tileNode : compositeNode.children()) {
    if (!equalsIgnoreCaseAscii(tileNode.name(), "tile")) {
      continue;
    }
    Brushes::CompositeItem::TileOffset offset;
    if (!parseCompositeTile(tileNode, offset)) {
      spdlog::warn(
          "[DoodadXmlHelper] Skipping malformed or out-of-range tile in composite under '{}'",
          brushName);
      continue;
    }

    for (const auto itemNode : tileNode.children()) {
      if (!equalsIgnoreCaseAscii(itemNode.name(), "item")) {
        continue;
      }
      const auto itemId = parseItemId(itemNode);
      if (itemId == 0) {
        continue;
      }
      offset.items.push_back({
          .itemId = itemId,
          .chance = parseChance(itemNode),
          .subtype = parseOptionalSubtype(itemNode, brushName),
      });
    }

    if (!offset.items.empty()) {
      composite.tiles.push_back(std::move(offset));
    }
  }
  return composite;
}

std::string resolveUniqueDoodadName(const std::string &baseName,
                                    const Brushes::BrushRegistry &registry) {
  for (size_t suffix = 2;; ++suffix) {
    std::string candidate = baseName + " " + std::to_string(suffix);
    const Brushes::IBrush *existing = registry.getBrush(candidate);
    if (!existing || existing->getType() == Brushes::BrushType::Placeholder) {
      return candidate;
    }
  }
}

} // namespace

void parseDoodadBrush(const pugi::xml_node &node,
                      const std::string &name,
                      uint32_t lookId,
                      const std::filesystem::path &sourceFile,
                      Brushes::BrushRegistry &brushRegistry) {
  std::string effectiveName = name;
  if (Brushes::IBrush *existing = brushRegistry.getBrush(name);
      existing && existing->getType() != Brushes::BrushType::Placeholder) {
    if (existing->getType() != Brushes::BrushType::Doodad) {
      spdlog::warn(
          "[DoodadXmlHelper] Duplicate brush '{}' in '{}' has mismatched type; keeping existing brush",
          name, sourceFile.filename().string());
      return;
    }
    effectiveName = resolveUniqueDoodadName(name, brushRegistry);
    brushRegistry.registerDuplicateBrushAlias(name, effectiveName);
    spdlog::warn(
        "[DoodadXmlHelper] Duplicate doodad brush '{}' in '{}'; registering separately as '{}'",
        name, sourceFile.filename().string(), effectiveName);
  }

  auto owned = std::make_unique<Brushes::DoodadBrush>(
      effectiveName, lookId, brushRegistry,
      readBoolAttribute(node, "draggable", false));
  Brushes::DoodadBrush *brush = owned.get();
  if (const auto desc = parsePreviewDescriptor(node); desc.isExplicit()) {
    brush->setPreviewDescriptor(desc);
  }
  markBrushMetadata(*brush, sourceFile);
  brushRegistry.addBrush(std::move(owned));

  brush->setRedoBorders(
      readBoolAttributeAlias(node, "redo_borders", "reborder", false));
  brush->setOneSize(readBoolAttribute(node, "one_size", false));
  brush->setRemoveOptionalBorder(
      readBoolAttribute(node, "remove_optional_border", false));
  brush->setOnBlocking(readBoolAttribute(node, "on_blocking", false));
  brush->setOnDuplicate(readBoolAttribute(node, "on_duplicate", false));

  if (brush->removesOptionalBorder() && !brush->needsBorderUpdate()) {
    spdlog::warn(
        "[DoodadXmlHelper] remove_optional_border on '{}' has no effect without redo_borders/reborder",
        effectiveName);
  }

  if (const auto thicknessAttr = node.attribute("thickness");
      thicknessAttr && !trimAsciiWhitespace(thicknessAttr.value()).empty()) {
    if (const auto parsed = parseThicknessRatio(thicknessAttr.value())) {
      brush->setThicknessRatio(parsed->numerator, parsed->denominator);
    } else {
      spdlog::warn(
          "[DoodadXmlHelper] Ignoring invalid thickness '{}' on doodad '{}'",
          thicknessAttr.value(), effectiveName);
    }
  }

  auto appendSingle = [&](const pugi::xml_node &itemNode,
                          Brushes::DoodadAlternative &alternative) {
    const auto chanceOpt = parseChanceAttribute(itemNode, effectiveName);
    if (!chanceOpt) {
      spdlog::warn(
          "[DoodadXmlHelper] Missing or malformed chance attribute on item under '{}'",
          effectiveName);
      return;
    }
    const auto itemId = parseItemId(itemNode);
    if (itemId != 0) {
      alternative.addSingleItem({
          .itemId = itemId,
          .chance = static_cast<uint32_t>(*chanceOpt),
          .subtype = parseOptionalSubtype(itemNode, effectiveName),
      });
    }
  };

  auto appendComposite = [&](const pugi::xml_node &compositeNode,
                             Brushes::DoodadAlternative &alternative) {
    const auto chanceOpt = parseChanceAttribute(compositeNode, effectiveName);
    if (!chanceOpt) {
      spdlog::warn(
          "[DoodadXmlHelper] Missing or malformed chance attribute on composite under '{}'",
          effectiveName);
      return;
    }
    auto composite = parseCompositeNode(compositeNode, effectiveName);
    if (!composite.tiles.empty()) {
      composite.chance = static_cast<uint32_t>(*chanceOpt);
      alternative.addComposite(std::move(composite));
    }
  };

  std::function<void(const pugi::xml_node &)> parseAlternativeContainer;
  parseAlternativeContainer = [&](const pugi::xml_node &parent) {
    Brushes::DoodadAlternative current;
    auto flushCurrent = [&]() {
      if (current.hasContent()) {
        brush->addAlternative(std::move(current));
        current = Brushes::DoodadAlternative{};
      }
    };
    for (const auto child : parent.children()) {
      const std::string_view tag = child.name();
      if (equalsIgnoreCaseAscii(tag, "item")) {
        appendSingle(child, current);
      } else if (equalsIgnoreCaseAscii(tag, "composite")) {
        appendComposite(child, current);
      } else if (equalsIgnoreCaseAscii(tag, "alternate")) {
        flushCurrent();
        parseAlternativeContainer(child);
      }
    }
    flushCurrent();
  };
  parseAlternativeContainer(node);
}

} // namespace MapEditor::IO
