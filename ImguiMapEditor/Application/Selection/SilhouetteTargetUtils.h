#pragma once

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct Creature;
class ITileOverrideProvider;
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

class TilePartCollector;

[[nodiscard]] bool hasAnimatedClientItem(const IO::ClientItem *data) noexcept;

[[nodiscard]] const Domain::Tile *
resolveEffectiveLiveTile(const Domain::ChunkedMap &map,
                         const Domain::ITileOverrideProvider *tile_override,
                         const Domain::Position &pos) noexcept;

[[nodiscard]] int computeSharedStep(int world_w, int world_h, int base_step,
                                    int max_dim, size_t max_pixels) noexcept;

/**
 * Shared silhouette layer-group classification:
 *   1 = Ground (or closed outer silhouette such as Carpet)
 *   2 = Ground border item
 *   3 = Upright / other item or creature
 */
[[nodiscard]] uint8_t classifyLayerGroup(const Domain::Selection::EntityId &id,
                                         const Domain::ItemType *type,
                                         bool use_closed_outer) noexcept;

[[nodiscard]] bool isItemSyntheticIndicator(
    const Domain::Item *item, const Domain::ItemType *type,
    const Services::ClientDataService *client_data,
    const Services::TechnicalItemRegistry *tech_items) noexcept;

void inspectTargetItem(const Domain::Item *item, const Domain::ItemType *type,
                       const Services::ClientDataService *client_data,
                       const Services::TechnicalItemRegistry *tech_items,
                       bool animate_items, bool zoom_allows_anim,
                       bool &out_synth, bool &out_animated) noexcept;

[[nodiscard]] bool isCreatureMissingAppearance(
    const Domain::Creature &creature,
    const Services::ClientDataService *client_data) noexcept;

[[nodiscard]] bool isCreatureAnimated(
    const Domain::Creature &creature,
    const Services::ClientDataService *client_data, bool animate_items,
    bool animate_creatures, float safe_zoom) noexcept;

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

using SilhouetteTargetPredicateFn = bool (*)(const Domain::Selection::EntityId &,
                                             const Domain::ItemType *,
                                             const Domain::Item *,
                                             const void *);

void predecodeTileTargets(TilePartCollector &collector,
                          const Domain::Tile &tile, const Domain::Position &pos,
                          SilhouetteTargetPredicateFn is_target_fn,
                          const void *user_data,
                          Services::SpriteManager *sprite_manager,
                          const Rendering::SpriteAlphaMaskCache *alpha_cache,
                          std::vector<uint32_t> &predecode_ids,
                          size_t max_sync_sprites, bool &out_exceeded_cap,
                          bool &out_decoded_any);

/**
 * Symmetrically suppresses straight tile-boundary seams between Pass 1 Ground
 * (`group_id == 1u`) and adjacent cross-tile Pass 2 Doomed Borders
 * (`group_id == 2u`), keeping outer curved Doomed arcs, Border-vs-Border edges,
 * and Upright (`group_id == 3u`) outlines crisp. Re-extracts CPU contour
 * segments when `extract_cpu_segments` is true and any edge bit was cleared.
 */
void suppressGroundDoomedBorderSeam(
    UnifiedSilhouetteResult &primary,
    const std::vector<uint8_t> &primary_groups, UnifiedSilhouetteResult &alert,
    const std::vector<uint8_t> &alert_groups, bool extract_cpu_segments,
    UnifiedSilhouetteScratch *scratch = nullptr);

} // namespace AppLogic
} // namespace MapEditor
