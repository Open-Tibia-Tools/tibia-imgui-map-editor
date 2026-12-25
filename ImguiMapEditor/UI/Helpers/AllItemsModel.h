#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace MapEditor {

namespace Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace Domain

namespace IO {
class ISpriteSource;
} // namespace IO

namespace Services {
class ClientDataService;
class TechnicalItemRegistry;
} // namespace Services

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace UI {

/**
 * Result of the cheap in-memory metadata classification pass for "All items".
 */
enum class EmptyPlaceholderState : uint8_t {
  NotEmpty = 0,       // Keep: has metadata, technical role, or non-Raw brush
  Empty,              // Empty placeholder: bare metadata and no non-zero sprites
  PendingSpriteCheck, // Bare metadata with non-zero sprite IDs; check pixels
};

/**
 * Returns true if an item definition belongs in the "All items" palette at all:
 * server_id in [100, 65535], valid client_id > 0, and non-deprecated group.
 */
[[nodiscard]] bool
isAllItemsCatalogCandidate(const Domain::ItemType &item) noexcept;

/**
 * Cheap in-memory placeholder check using metadata, TechnicalItemRegistry,
 * non-Raw BrushRegistry ownership, and sprite_ids presence (zero sprite I/O).
 */
[[nodiscard]] EmptyPlaceholderState classifyEmptyPlaceholderMetadata(
    const Domain::ItemType &item,
    const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *technicalItems,
    const Brushes::BrushRegistry *brushRegistry) noexcept;

/**
 * Returns true if at least one non-zero sprite ID in item.sprite_ids has a
 * visible pixel (alpha != 0), caching per-sprite results in spriteVisibleCache.
 * When spriteSource is null, returns true conservatively if any non-zero sprite
 * ID is present.
 */
[[nodiscard]] bool
hasAnyVisibleSprite(const Domain::ItemType &item,
                    IO::ISpriteSource *spriteSource,
                    std::unordered_map<uint32_t, bool> &spriteVisibleCache);

/**
 * Matches a lowercased multi-token / wildcard query against an item's
 * lowercased display name, server ID, and client ID.
 */
[[nodiscard]] bool matchesAllItemsQuery(std::string_view query,
                                        std::string_view lowerName,
                                        uint16_t serverId,
                                        uint32_t clientId);

} // namespace UI
} // namespace MapEditor
