#pragma once

#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "IO/Readers/DatReaderBase.h"
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace MapEditor {

namespace IO {
class ISpriteSource;
} // namespace IO

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace Rendering {

class SpriteAlphaMaskCache;

/**
 * Axis-aligned pixel rectangle for a single emitted sprite part.
 * Coordinates are in the caller's pixel space (tile-local world pixels when
 * origin = (0, 0) and scale = 1.0f), matching ItemRenderer / CreatureRenderer.
 * Contract: omits std::round(); expects integer-pixel origin_x/y and
 * scale == 1.0f for exact pixel parity with ItemRenderer / CreatureRenderer.
 */
struct SpritePartRect {
  uint32_t spriteId = 0;
  float left = 0.0f;
  float top = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  uint16_t texW = 32;
  uint16_t texH = 32;
  uint16_t layerIndex = 0;
  uint16_t cellIndex = 0;
};

/**
 * Lightweight, zero-allocation callback wrapper to resolve sprite pixel
 * dimensions {texW, texH} for multi-tile and Protobuf (64x64/64x32/32x64)
 * layout calculation.
 */
struct SpriteDimensionsResolver {
  using Callback = std::pair<uint16_t, uint16_t> (*)(uint32_t sprite_id,
                                                     const void *user_data);

  Callback fn = nullptr;
  const void *user_data = nullptr;

  [[nodiscard]] std::pair<uint16_t, uint16_t>
  resolve(uint32_t sprite_id) const noexcept {
    if (!fn || sprite_id == 0) {
      return {32u, 32u};
    }
    const auto [w, h] = fn(sprite_id, user_data);
    return {w > 0 ? w : uint16_t{32u}, h > 0 ? h : uint16_t{32u}};
  }

  [[nodiscard]] static SpriteDimensionsResolver
  fromSpriteManager(const Services::SpriteManager *sprite_manager) noexcept;
  [[nodiscard]] static SpriteDimensionsResolver
  fromAlphaMaskCache(const SpriteAlphaMaskCache *mask_cache) noexcept;
  [[nodiscard]] static SpriteDimensionsResolver
  fromSpriteSource(const IO::ISpriteSource *sprite_source) noexcept;
};

struct ItemPartGeometryParams {
  int tile_x = 0;
  int tile_y = 0;
  int tile_z = 0;
  float elevation = 0.0f; // Accumulated world-pixel elevation before this item
  bool has_subtype = false;
  uint16_t subtype = 0;
  bool hook_south = false;
  bool hook_east = false;
  int64_t anim_global_ms = 0;
  bool show_animations = true;
  float zoom = 1.0f;
  uint32_t sprite_id_offset = 0;
  float origin_x = 0.0f;
  float origin_y = 0.0f;
  float scale = 1.0f;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  bool include_empty_slots = false;
};

struct CreaturePartGeometryParams {
  int tile_x = 0;
  int tile_y = 0;
  int tile_z = 0;
  uint8_t direction = 2;  // Overridden by creature.direction in computeCreaturePartRects
  float elevation = 0.0f; // Accumulated world-pixel elevation before creature
  int64_t anim_global_ms = 0;
  int64_t anim_creature_ms = 0;
  bool show_item_animations = true;
  bool show_animations = true;
  float zoom = 1.0f;
  float origin_x = 0.0f;
  float origin_y = 0.0f;
  float scale = 1.0f;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  bool include_empty_slots = false;
};

/**
 * Shared outfit helpers used by both CreatureRenderer and SpriteGeometry.
 */
[[nodiscard]] bool
shouldReverseOutfitAddons(const IO::DatItemFragment &data, int dir) noexcept;

[[nodiscard]] const std::vector<uint32_t> &
selectOutfitSprites(const IO::ClientItem &data,
                    bool use_walking_group) noexcept;

[[nodiscard]] size_t
fillOutfitAddonOrder(const IO::ClientItem &data, int pattern_y_count,
                     uint16_t addons, int dir,
                     std::array<int, 32> &out_order) noexcept;

/**
 * Compute exact sprite part rectangles for an item in draw order.
 * Shared single source of truth used by ItemRenderer::emitMultiSpriteGrid()
 * and hit-testing/silhouette builders.
 * Clears out_parts before appending.
 */
void computeItemPartRects(const Domain::ItemType &item_type,
                          const ItemPartGeometryParams &params,
                          const SpriteDimensionsResolver &dims,
                          std::vector<SpritePartRect> &out_parts);

/**
 * Compute exact sprite part rectangles for an already-resolved outfit +
 * optional mount in draw order (mount first, then base + addons).
 * Matches CreatureRenderer::queueResolvedOutfit() / emitOutfitGrid() 1:1.
 * Clears out_parts before appending. Returns false if outfit has no sprites.
 */
[[nodiscard]] bool
computeOutfitPartRects(const Domain::Outfit &outfit,
                       const IO::ClientItem *outfit_data,
                       const IO::ClientItem *mount_data,
                       const CreaturePartGeometryParams &params,
                       const SpriteDimensionsResolver &dims,
                       std::vector<SpritePartRect> &out_parts);

/**
 * Compute exact sprite part rectangles for a map creature (handling outfit
 * lookup, lookItem disguise, mounts, addons, and animation/LOD gating).
 * Clears out_parts before appending. Returns false if the creature falls back
 * to a 32x32 placeholder quad at (shifted_x, shifted_y).
 */
[[nodiscard]] bool
computeCreaturePartRects(const Domain::Creature &creature,
                         const CreaturePartGeometryParams &params,
                         const Services::ClientDataService *client_data,
                         const SpriteDimensionsResolver &dims,
                         std::vector<SpritePartRect> &out_parts);

/**
 * Compute SE search radius in tiles needed so tall/wide sprites + draw offsets
 * + max tile elevation (24px) protruding NW onto the cursor tile are never
 * clipped during pixel-perfect picking. Clamped to [4, 14].
 */
[[nodiscard]] constexpr int
computeSelectionSearchRangeTiles(uint32_t maxSpriteDimPx,
                                 uint32_t maxDrawOffsetPx = 64u) noexcept {
  const uint64_t sprite_overhang =
      (maxSpriteDimPx > 32u) ? static_cast<uint64_t>(maxSpriteDimPx - 32u)
                             : 0u;
  const uint64_t total_px =
      sprite_overhang + static_cast<uint64_t>(maxDrawOffsetPx) +
      static_cast<uint64_t>(Config::Rendering::MAX_TILE_ELEVATION);
  const uint64_t tiles = (total_px + 31u) / 32u;
  if (tiles < 4u) {
    return 4;
  }
  if (tiles > 14u) {
    return 14;
  }
  return static_cast<int>(tiles);
}

} // namespace Rendering
} // namespace MapEditor
