#include "DoodadXmlHelper.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "IO/BrushXmlCommon.h"
#include "IO/BrushXmlReader.h"
#include <functional>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cctype>
#include <optional>

namespace MapEditor::IO {

namespace {

bool isValidInteger(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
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

std::optional<int32_t> parseChanceAttribute(const pugi::xml_node &node) {
  auto attr = node.attribute("chance");
  if (!attr) {
    return std::nullopt; // Missing
  }
  std::string_view val = attr.value();
  if (!isValidInteger(val)) {
    return std::nullopt; // Malformed
  }
  int32_t chanceVal = attr.as_int(1);
  if (chanceVal < 0) {
    chanceVal = 0; // Clamp negative values to zero
  }
  return chanceVal;
}

bool parseCompositeTile(const pugi::xml_node &tileNode, Brushes::CompositeItem::TileOffset &offset) {
  auto xAttr = tileNode.attribute("x");
  auto yAttr = tileNode.attribute("y");
  auto zAttr = tileNode.attribute("z");

  if (!xAttr || !yAttr) {
    return false; // Require x and y
  }
  if (!isValidInteger(xAttr.value()) || !isValidInteger(yAttr.value())) {
    return false; // Malformed x or y
  }
  if (zAttr && !isValidInteger(zAttr.value())) {
    return false; // Malformed z
  }

  int32_t dx = xAttr.as_int();
  int32_t dy = yAttr.as_int();
  int32_t dz = zAttr ? zAttr.as_int() : 0;

  if (dx < -32 || dx > 32 || dy < -32 || dy > 32 || dz < -15 || dz > 15) {
    return false; // Out of range
  }

  offset.dx = dx;
  offset.dy = dy;
  offset.dz = dz;
  return true;
}

Brushes::CompositeItem parseCompositeNode(const pugi::xml_node &compositeNode, const std::string &brushName) {
  Brushes::CompositeItem composite;
  for (const auto tileNode : compositeNode.children("tile")) {
    Brushes::CompositeItem::TileOffset offset;
    if (!parseCompositeTile(tileNode, offset)) {
      spdlog::warn("[DoodadXmlHelper] skipping malformed or out-of-range tile in composite under '{}'", brushName);
      continue;
    }

    for (const auto itemNode : tileNode.children("item")) {
      const auto itemId = parseItemId(itemNode);
      if (itemId == 0) {
        continue;
      }
      offset.items.push_back({
          .itemId = itemId,
          .chance = parseChance(itemNode),
          .subtype = static_cast<uint16_t>(itemNode.attribute("subtype").as_uint(1))
      });
    }

    if (!offset.items.empty()) {
      composite.tiles.push_back(std::move(offset));
    }
  }
  return composite;
}

} // namespace

void parseDoodadBrush(const pugi::xml_node &node,
                      const std::string &name,
                      uint32_t lookId,
                      const std::filesystem::path &sourceFile,
                      Brushes::BrushRegistry &brushRegistry) {
  Brushes::DoodadBrush *brush = nullptr;
  bool created = false;
  if (Brushes::IBrush *existing = brushRegistry.getBrush(name);
      existing && existing->getType() != Brushes::BrushType::Placeholder) {
    if (existing->getType() != Brushes::BrushType::Doodad) {
      spdlog::warn(
          "[DoodadXmlHelper] Duplicate brush '{}' has mismatched type; keeping existing brush",
          name);
      return;
    }
    brush = static_cast<Brushes::DoodadBrush *>(existing);
    if (const auto desc = parsePreviewDescriptor(node); desc.isExplicit()) {
      brush->setPreviewDescriptor(desc);
    }
    markBrushMetadata(*brush, sourceFile);
  } else {
    auto owned = std::make_unique<Brushes::DoodadBrush>(
        name, lookId, brushRegistry,
        readBoolAttribute(node, "draggable", false));
    brush = owned.get();
    if (const auto desc = parsePreviewDescriptor(node); desc.isExplicit()) {
      brush->setPreviewDescriptor(desc);
    }
    markBrushMetadata(*brush, sourceFile);
    brushRegistry.addBrush(std::move(owned));
    created = true;
  }

  if (created || node.attribute("redo_borders") || node.attribute("reborder")) {
    brush->setRedoBorders(
        readBoolAttributeAlias(node, "redo_borders", "reborder", false));
  }
  if (created || node.attribute("one_size")) {
    brush->setOneSize(readBoolAttribute(node, "one_size", false));
  }
  if (created || node.attribute("remove_optional_border")) {
    brush->setRemoveOptionalBorder(
        readBoolAttribute(node, "remove_optional_border", false));
  }
  if (created || node.attribute("on_blocking")) {
    brush->setOnBlocking(readBoolAttribute(node, "on_blocking", false));
  }
  if (created || node.attribute("on_duplicate")) {
    brush->setOnDuplicate(readBoolAttribute(node, "on_duplicate", false));
  }

  if (brush->removesOptionalBorder() && !brush->needsBorderUpdate()) {
    spdlog::warn(
        "[DoodadXmlHelper] remove_optional_border on '{}' has no effect without redo_borders/reborder",
        name);
  }

  if (const auto thickness = parseThicknessValue(node.attribute("thickness").as_string());
      thickness.has_value()) {
    brush->setThickness(*thickness);
  }

  auto appendSingle = [&](const pugi::xml_node &itemNode,
                          Brushes::DoodadAlternative &alternative) {
    const auto chanceOpt = parseChanceAttribute(itemNode);
    if (!chanceOpt) {
      spdlog::warn("[DoodadXmlHelper] missing or malformed chance attribute on item under '{}'", name);
      return;
    }
    const auto itemId = parseItemId(itemNode);
    if (itemId != 0) {
      alternative.addSingleItem({
          .itemId = itemId,
          .chance = static_cast<uint32_t>(*chanceOpt),
          .subtype = static_cast<uint16_t>(itemNode.attribute("subtype").as_uint(1))
      });
    }
  };

  auto appendComposite = [&](const pugi::xml_node &compositeNode,
                             Brushes::DoodadAlternative &alternative) {
    const auto chanceOpt = parseChanceAttribute(compositeNode);
    if (!chanceOpt) {
      spdlog::warn("[DoodadXmlHelper] missing or malformed chance attribute on composite under '{}'", name);
      return;
    }
    auto composite = parseCompositeNode(compositeNode, name);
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
      if (tag == "item") {
        appendSingle(child, current);
      } else if (tag == "composite") {
        appendComposite(child, current);
      } else if (tag == "alternate") {
        flushCurrent();
        parseAlternativeContainer(child);
      }
    }
    flushCurrent();
  };
  parseAlternativeContainer(node);
}

} // namespace MapEditor::IO
