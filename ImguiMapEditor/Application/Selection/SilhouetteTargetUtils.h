#pragma once

#include "Rendering/Tile/SpriteGeometry.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace Domain

namespace IO {
struct DatItemFragment;
using ClientItem = DatItemFragment;
} // namespace IO

namespace Rendering {
class SpriteAlphaMaskCache;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace AppLogic {

[[nodiscard]] bool hasAnimatedClientItem(const IO::ClientItem *data) noexcept;

[[nodiscard]] bool isItemSyntheticIndicator(
    const Domain::Item *item, const Domain::ItemType *type,
    const Services::ClientDataService *client_data,
    const Services::TechnicalItemRegistry *tech_items) noexcept;

[[nodiscard]] bool isCreatureAnimatedOnTile(
    const Domain::Tile &tile, const Services::ClientDataService *client_data,
    bool animate_items, bool animate_creatures, float safe_zoom) noexcept;

/**
 * Synchronously predecodes up to `max_sync_sprites` unique missing alpha masks
 * from `parts` into `sprite_manager`, recording decoded sprite IDs into
 * `predecode_ids`. Sets `*out_exceeded_cap` when the per-frame cap is hit and
 * `*out_decoded_any` whenever at least one sprite mask was decoded.
 */
void predecodeSpriteParts(std::span<const Rendering::SpritePartRect> parts,
                          Services::SpriteManager *sprite_manager,
                          const Rendering::SpriteAlphaMaskCache *alpha_cache,
                          std::vector<uint32_t> &predecode_ids,
                          size_t max_sync_sprites,
                          bool *out_exceeded_cap = nullptr,
                          bool *out_decoded_any = nullptr);

} // namespace AppLogic
} // namespace MapEditor
