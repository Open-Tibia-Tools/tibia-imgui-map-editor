#pragma once

#include "Domain/ItemType.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace MapEditor::UI {

/**
 * Resolves the editor/hook suffix appended to RAW item names.
 */
[[nodiscard]] inline std::string_view
resolveRawItemSuffix(const Domain::ItemType *itemType) noexcept {
  if (!itemType) {
    return {};
  }
  if (!itemType->editor_suffix.empty()) {
    return itemType->editor_suffix;
  }
  if (itemType->hookSouth()) {
    return " (Hook South)";
  }
  if (itemType->hookEast()) {
    return " (Hook East)";
  }
  return {};
}

/**
 * Formats an unprefixed RAW item name with its editor/hook suffix.
 * Returns an empty string when the item has no name.
 */
[[nodiscard]] inline std::string
formatRawItemNameOnly(const Domain::ItemType *itemType) {
  if (!itemType || itemType->name.empty()) {
    return {};
  }
  const std::string_view suffix = resolveRawItemSuffix(itemType);
  if (suffix.empty()) {
    return itemType->name;
  }
  return std::format("{}{}", itemType->name, suffix);
}

/**
 * Formats a palette grid display name for a RAW item ("<id> - <name><suffix>",
 * or "<id>" when unnamed).
 */
[[nodiscard]] inline std::string
formatRawDisplayName(uint16_t serverId, const Domain::ItemType *itemType) {
  if (itemType && !itemType->name.empty()) {
    return std::format("{} - {}{}", serverId, itemType->name,
                       resolveRawItemSuffix(itemType));
  }
  return std::to_string(serverId);
}

/**
 * Formats a tooltip card title for a RAW brush/item ("<id> - <name><suffix>",
 * "<id> - Item <id><suffix>" when unnamed, or "Item <id>"/"RAWBrush" when type
 * metadata is unavailable).
 */
[[nodiscard]] inline std::string
formatRawBrushTitle(uint32_t itemId, const Domain::ItemType *itemType) {
  if (!itemType) {
    return itemId != 0 ? std::format("Item {}", itemId)
                       : std::string("RAWBrush");
  }
  const std::string_view suffix = resolveRawItemSuffix(itemType);
  if (!itemType->name.empty()) {
    return std::format("{} - {}{}", itemId, itemType->name, suffix);
  }
  return std::format("{} - Item {}{}", itemId, itemId, suffix);
}

} // namespace MapEditor::UI
