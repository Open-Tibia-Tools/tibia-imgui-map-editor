#include "Application/Selection/SilhouetteTargetUtils.h"

#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include <algorithm>
#include <array>

namespace MapEditor::AppLogic {

bool hasAnimatedClientItem(const IO::ClientItem *data) noexcept {
  return data != nullptr &&
         (data->frames > 1 || data->idle_frames > 1 || data->walk_frames > 1);
}

const Domain::Tile *
resolveEffectiveLiveTile(const Domain::ChunkedMap &map,
                         const Domain::ITileOverrideProvider *tile_override,
                         const Domain::Position &pos) noexcept {
  if (tile_override) {
    const Domain::TileOverrideView view =
        tile_override->resolveOverride(pos.x, pos.y, pos.z);
    if (view.kind == Domain::TileOverrideKind::Replace) return view.tile;
    if (view.kind == Domain::TileOverrideKind::Delete) return nullptr;
  }
  return map.getTile(pos);
}

int computeSharedStep(int world_w, int world_h, int base_step, int max_dim,
                      size_t max_pixels) noexcept {
  int step = std::clamp(base_step, 1, 32);
  auto dimFor = [](int d, int s) noexcept { return (d + s - 1) / s; };
  while (step < 32) {
    const int mw = dimFor(world_w, step);
    const int mh = dimFor(world_h, step);
    if (mw <= max_dim && mh <= max_dim &&
        static_cast<size_t>(mw) * static_cast<size_t>(mh) <= max_pixels) {
      break;
    }
    ++step;
  }
  return step;
}

uint8_t classifyLayerGroup(const Domain::Selection::EntityId &id,
                           const Domain::ItemType *type,
                           bool use_closed_outer) noexcept {
  if (use_closed_outer || id.type == Domain::Selection::EntityType::Ground) {
    return 1u;
  }
  if (id.type == Domain::Selection::EntityType::Item && type != nullptr &&
      (type->isBorder() || type->isRegisteredBorder())) {
    return 2u;
  }
  return 3u;
}

bool isItemSyntheticIndicator(
    const Domain::Item *item, const Domain::ItemType *type,
    const Services::ClientDataService *client_data,
    const Services::TechnicalItemRegistry *tech_items) noexcept {
  if (!item || !type || !type->isValidForRendering() ||
      item->isInvalidOtbmItem() || type->sprite_ids.empty()) {
    return true;
  }
  return Rendering::classifyTechnicalItem(type, client_data, tech_items) !=
         Core::TileIndicatorType::None;
}

void inspectTargetItem(const Domain::Item *item, const Domain::ItemType *type,
                       const Services::ClientDataService *client_data,
                       const Services::TechnicalItemRegistry *tech_items,
                       bool animate_items, bool zoom_allows_anim,
                       bool &out_synth, bool &out_animated) noexcept {
  if (item &&
      isItemSyntheticIndicator(item, type, client_data, tech_items)) {
    out_synth = true;
  }
  if (!out_animated && animate_items && zoom_allows_anim && type &&
      type->frames > 1) {
    out_animated = true;
  }
}

bool isCreatureMissingAppearance(
    const Domain::Creature &creature,
    const Services::ClientDataService *client_data) noexcept {
  return client_data &&
         !Domain::hasAppearance(client_data->resolveCreatureDisplayOutfit(
             creature.outfit, creature.name, creature.is_npc));
}

bool isCreatureAnimated(const Domain::Creature &creature,
                        const Services::ClientDataService *client_data,
                        bool animate_items, bool animate_creatures,
                        float safe_zoom) noexcept {
  if (!client_data) {
    return false;
  }
  const Domain::Outfit outfit = client_data->resolveCreatureDisplayOutfit(
      creature.outfit, creature.name, creature.is_npc);
  if (!Domain::hasAppearance(outfit)) {
    return false;
  }
  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    if (!animate_items) {
      return false;
    }
    const Domain::ItemType *it =
        client_data->resolveItemTypeByLookId(outfit.lookItem);
    return it != nullptr && it->frames > 1;
  }
  if (!animate_creatures || Rendering::LODPolicy::isLodActive(safe_zoom)) {
    return false;
  }
  const IO::ClientItem *od =
      outfit.lookType > 0 ? client_data->getOutfitData(outfit.lookType)
                          : nullptr;
  const IO::ClientItem *md =
      outfit.lookMount > 0 ? client_data->getOutfitData(outfit.lookMount)
                           : nullptr;
  return hasAnimatedClientItem(od) || hasAnimatedClientItem(md);
}

bool isCreatureAnimatedOnTile(
    const Domain::Tile &tile, const Services::ClientDataService *client_data,
    bool animate_items, bool animate_creatures, float safe_zoom) noexcept {
  if (const Domain::Creature *m = tile.getMonster()) {
    if (isCreatureAnimated(*m, client_data, animate_items, animate_creatures,
                           safe_zoom)) {
      return true;
    }
  }
  if (const Domain::Creature *n = tile.getNpc()) {
    if (isCreatureAnimated(*n, client_data, animate_items, animate_creatures,
                           safe_zoom)) {
      return true;
    }
  }
  return false;
}

void predecodeSpriteParts(std::span<const Rendering::SpritePartRect> parts,
                          Services::SpriteManager *sprite_manager,
                          const Rendering::SpriteAlphaMaskCache *alpha_cache,
                          std::vector<uint32_t> &predecode_ids,
                          size_t max_sync_sprites, bool *out_exceeded_cap,
                          bool *out_decoded_any) {
  if (!alpha_cache) {
    return;
  }
  for (const auto &part : parts) {
    if (part.spriteId == 0u || alpha_cache->hasMask(part.spriteId)) {
      continue;
    }
    if (std::find(predecode_ids.begin(), predecode_ids.end(), part.spriteId) !=
        predecode_ids.end()) {
      continue;
    }
    if (predecode_ids.size() >= max_sync_sprites) {
      if (out_exceeded_cap) {
        *out_exceeded_cap = true;
      }
      return;
    }
    predecode_ids.push_back(part.spriteId);
    if (sprite_manager &&
        sprite_manager->ensureAlphaMaskLoaded(part.spriteId)) {
      if (out_decoded_any) {
        *out_decoded_any = true;
      }
    }
  }
}

void predecodeTileTargets(TilePartCollector &collector,
                          const Domain::Tile &tile, const Domain::Position &pos,
                          SilhouetteTargetPredicateFn is_target_fn,
                          const void *user_data,
                          Services::SpriteManager *sprite_manager,
                          const Rendering::SpriteAlphaMaskCache *alpha_cache,
                          std::vector<uint32_t> &predecode_ids,
                          size_t max_sync_sprites, bool &out_exceeded_cap,
                          bool &out_decoded_any) {
  if (!alpha_cache || !is_target_fn) {
    return;
  }
  collector.visitTileClassified(
      tile, pos, 0.0f, 0.0f, /*fallback_frame0=*/false,
      [is_target_fn, user_data](const Domain::Selection::EntityId &id,
                                const Domain::ItemType *t,
                                const Domain::Item *it) {
        return is_target_fn(id, t, it, user_data) ? SilhouetteMaskRole::Target
                                                  : SilhouetteMaskRole::Ignore;
      },
      [](const Domain::Selection::EntityId &, SilhouetteMaskRole role,
         const Domain::ItemType *, float, float, float,
         const Rendering::SpriteDimensionsResolver &) {
        return role == SilhouetteMaskRole::Target;
      },
      [&](const Domain::Selection::EntityId &, SilhouetteMaskRole,
          const Domain::ItemType *, const Domain::Item *,
          const std::vector<Rendering::SpritePartRect> &parts) {
        predecodeSpriteParts(parts, sprite_manager, alpha_cache, predecode_ids,
                             max_sync_sprites, &out_exceeded_cap,
                             &out_decoded_any);
      });
}

void suppressGroundDoomedBorderSeam(
    UnifiedSilhouetteResult &primary,
    const std::vector<uint8_t> &primary_groups, UnifiedSilhouetteResult &alert,
    const std::vector<uint8_t> &alert_groups, bool extract_cpu_segments,
    UnifiedSilhouetteScratch *scratch) {
  auto &p = primary.mask;
  auto &a = alert.mask;
  if (!p.isValid() || !a.isValid() || p.step <= 0 || p.step != a.step ||
      p.origin != a.origin) {
    return;
  }
  const int dx_px = p.min_x - a.min_x;
  const int dy_px = p.min_y - a.min_y;
  if ((dx_px % p.step) != 0 || (dy_px % p.step) != 0) {
    return;
  }
  const size_t p_cells = static_cast<size_t>(p.width) * p.height;
  const size_t a_cells = static_cast<size_t>(a.width) * a.height;
  if (primary_groups.size() != p_cells || alert_groups.size() != a_cells ||
      p.packed_r8.size() != p_cells || a.packed_r8.size() != a_cells) {
    return;
  }

  const int dx_cells = dx_px / p.step;
  const int dy_cells = dy_px / p.step;

  struct CardinalDir {
    int ox;
    int oy;
    uint8_t alert_bit;
    uint8_t primary_bit;
  };
  static constexpr std::array<CardinalDir, 4> kDirs{{
      {0, -1, UnifiedMaskData::kBitEdgeTop, UnifiedMaskData::kBitEdgeBot},
      {0, 1, UnifiedMaskData::kBitEdgeBot, UnifiedMaskData::kBitEdgeTop},
      {-1, 0, UnifiedMaskData::kBitEdgeLeft, UnifiedMaskData::kBitEdgeRight},
      {1, 0, UnifiedMaskData::kBitEdgeRight, UnifiedMaskData::kBitEdgeLeft},
  }};
  constexpr uint8_t kGroupGround = 1u;
  constexpr uint8_t kGroupBorder = 2u;

  bool any_cleared = false;
  for (int ay = 0; ay < a.height; ++ay) {
    const size_t a_row = static_cast<size_t>(ay) * a.width;
    for (int ax = 0; ax < a.width; ++ax) {
      const size_t a_idx = a_row + ax;
      uint8_t &ab = a.packed_r8[a_idx];
      if ((ab & UnifiedMaskData::kBitVisible) == 0u ||
          alert_groups[a_idx] != kGroupBorder) {
        continue;
      }
      const int px0 = ax - dx_cells;
      const int py0 = ay - dy_cells;
      if (px0 >= 0 && px0 < p.width && py0 >= 0 && py0 < p.height) {
        const size_t p_same = static_cast<size_t>(py0) * p.width + px0;
        if ((p.packed_r8[p_same] & UnifiedMaskData::kBitVisible) != 0u) {
          continue;
        }
      }
      for (const auto &d : kDirs) {
        if ((ab & d.alert_bit) == 0u) {
          continue;
        }
        const int npx = px0 + d.ox;
        const int npy = py0 + d.oy;
        if (npx < 0 || npx >= p.width || npy < 0 || npy >= p.height) {
          continue;
        }
        const size_t p_idx = static_cast<size_t>(npy) * p.width + npx;
        uint8_t &pb = p.packed_r8[p_idx];
        if ((pb & UnifiedMaskData::kBitVisible) != 0u &&
            primary_groups[p_idx] == kGroupGround) {
          ab = static_cast<uint8_t>(ab & ~d.alert_bit);
          pb = static_cast<uint8_t>(pb & ~d.primary_bit);
          any_cleared = true;
        }
      }
    }
  }

  if (extract_cpu_segments && any_cleared) {
    SilhouetteRaster::extractContourSegmentsFromPackedMask(
        p, primary.contour_segments, scratch);
    SilhouetteRaster::extractContourSegmentsFromPackedMask(
        a, alert.contour_segments, scratch);
  }
}

} // namespace MapEditor::AppLogic
