#include "Presentation/Overlays/PreviewRenderTraversal.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace MapEditor::Presentation {

Rendering::SpriteDimensionsResolver makePreviewDimsResolver(
    const Services::SpriteManager *spriteManager,
    const Services::ClientDataService *clientData) noexcept {
  if (spriteManager) {
    return Rendering::SpriteDimensionsResolver::fromSpriteManager(
        spriteManager);
  }
  if (clientData && clientData->getSpriteSource()) {
    return Rendering::SpriteDimensionsResolver::fromSpriteSource(
        clientData->getSpriteSource().get());
  }
  return {};
}

const Domain::ItemType *
resolvePreviewDomainItemType(const Domain::Item *item,
                             const Services::ClientDataService *clientData) {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

bool isPreviewDrawableOccluderItem(
    const Domain::ItemType *type, const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *techItems) {
  return type && type->isValidForRendering() && !type->sprite_ids.empty() &&
         UI::Utils::resolveItemIndicator(type, clientData, techItems) ==
             Core::TileIndicatorType::None;
}

Services::Preview::PreviewItemData
makePreviewItemFromDomain(const Domain::Item &item) noexcept {
  const uint16_t sub = static_cast<uint16_t>(item.getSubtype());
  return Services::Preview::PreviewItemData(item.getServerId(), sub, 0.0f, sub);
}

const Domain::Outfit *
resolvePreviewCreatureOutfit(const Services::Preview::PreviewTileData &tile,
                             const Services::ClientDataService *clientData) {
  if (!tile.creature_name.has_value()) {
    return nullptr;
  }
  const Domain::Outfit *inst =
      tile.creature_outfit.has_value() ? &*tile.creature_outfit : nullptr;
  if (clientData) {
    return clientData->resolveCreatureDisplayOutfitPtr(
        inst, *tile.creature_name, tile.creature_is_npc);
  }
  return (inst && Domain::hasAppearance(*inst)) ? inst : nullptr;
}

bool isPreviewClientItemAnimated(const IO::ClientItem *data) noexcept {
  return data != nullptr &&
         (data->frames > 1 || data->idle_frames > 1 || data->walk_frames > 1);
}

void resolvePreviewTileItemsAndHooks(
    const Services::Preview::PreviewTileData &tile,
    const Services::ClientDataService *clientData,
    std::vector<const Domain::ItemType *> &outTypes,
    Rendering::ResolvedTileHooks &outHooks) {
  const size_t n = tile.items.size();
  outTypes.assign(n, nullptr);
  for (size_t i = 0; i < n; ++i) {
    const auto &it = tile.items[i];
    const auto *type = (clientData && it.itemId != 0)
                           ? clientData->getItemTypeByServerId(it.itemId)
                           : nullptr;
    outTypes[i] = type;
    outHooks.accumulate(type);
  }
}

Rendering::ResolvedTileHooks resolvePreviewHangableHooks(
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const Domain::ChunkedMap *map, const Services::ClientDataService *clientData,
    bool previewHookSouth, bool previewHookEast, bool replaceMapHooks) {
  Rendering::ResolvedTileHooks hooks;
  if (!itemType.isHangable()) {
    return hooks;
  }
  hooks.hook_south = itemType.visualHookSouth() || previewHookSouth;
  hooks.hook_east = itemType.visualHookEast() || previewHookEast;
  if (!replaceMapHooks && map) {
    if (const auto *mapTile = map->getTile(worldPos)) {
      auto acc = [&](const Domain::Item *ti) {
        if (!ti) {
          return;
        }
        const auto *t =
            ti->getType()
                ? ti->getType()
                : (clientData
                       ? clientData->getItemTypeByServerId(ti->getServerId())
                       : nullptr);
        hooks.accumulate(t);
      };
      if (mapTile->hasGround()) {
        acc(mapTile->getGround());
      }
      for (const auto &ti : mapTile->getItems()) {
        acc(ti.get());
      }
    }
  }
  return hooks;
}

void computePreviewItemPartRects(
    const Services::Preview::PreviewItemData &item,
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const glm::vec2 &originPx, float elevationWorldPx, float scale, float zoom,
    const Domain::ChunkedMap *map, const Services::ClientDataService *clientData,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool previewHookSouth, bool previewHookEast, bool replaceMapHooks,
    const Rendering::SpriteDimensionsResolver &dims,
    std::vector<Rendering::SpritePartRect> &outParts) {
  outParts.clear();
  if (itemType.sprite_ids.empty()) {
    return;
  }
  const uint16_t resolvedSubtype =
      item.explicit_subtype.has_value()
          ? *item.explicit_subtype
          : (itemType.isFluidContainer() ? Domain::LIQUID_NONE
                                         : static_cast<uint16_t>(item.subtype));
  const auto hooks = resolvePreviewHangableHooks(
      itemType, worldPos, map, clientData, previewHookSouth, previewHookEast,
      replaceMapHooks);

  Rendering::ItemPartGeometryParams params{};
  params.tile_x = worldPos.x;
  params.tile_y = worldPos.y;
  params.tile_z = worldPos.z;
  params.elevation = elevationWorldPx;
  params.has_subtype = true;
  params.subtype = resolvedSubtype;
  params.hook_south = hooks.hook_south;
  params.hook_east = hooks.hook_east;
  params.anim_global_ms = animTicks ? animTicks->global_ms : 0;
  params.show_animations = animateItems && animTicks != nullptr;
  params.zoom = zoom;
  params.origin_x = originPx.x;
  params.origin_y = originPx.y;
  params.scale = scale;
  params.fluid_mapping = resolvePreviewFluidMapping(map, clientData);
  Rendering::computeItemPartRects(itemType, params, dims, outParts);
}

bool computePreviewCreaturePartRects(
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, const glm::vec2 &originPx,
    float elevationWorldPx, float scale, float zoom,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *clientData,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool animateCreatures, const Rendering::SpriteDimensionsResolver &dims,
    std::vector<Rendering::SpritePartRect> &outParts, bool &outIsAnimated) {
  outParts.clear();
  outIsAnimated = false;
  if (!clientData) {
    return false;
  }
  const Domain::Outfit *outfit = resolvePreviewCreatureOutfit(tile, clientData);
  if (!outfit) {
    return false;
  }
  const Domain::FluidMapping fluidMapping =
      resolvePreviewFluidMapping(map, clientData);

  if (outfit->lookType == 0 && outfit->lookItem > 0) {
    const Domain::ItemType *itemType =
        clientData->resolveItemTypeByLookId(outfit->lookItem);
    if (!itemType || itemType->sprite_ids.empty()) {
      return false;
    }
    outIsAnimated = (itemType->frames > 1);
    Rendering::ItemPartGeometryParams ip{};
    ip.tile_x = worldPos.x;
    ip.tile_y = worldPos.y;
    ip.tile_z = worldPos.z;
    ip.elevation = elevationWorldPx;
    ip.has_subtype = false;
    ip.anim_global_ms = animTicks ? animTicks->global_ms : 0;
    ip.show_animations = animateItems && animTicks != nullptr;
    ip.zoom = zoom;
    ip.origin_x = originPx.x;
    ip.origin_y = originPx.y;
    ip.scale = scale;
    ip.fluid_mapping = fluidMapping;
    Rendering::computeItemPartRects(*itemType, ip, dims, outParts);
    return !outParts.empty();
  }

  if (outfit->lookType <= 0) {
    return false;
  }
  const IO::ClientItem *outfitData =
      clientData->getOutfitData(outfit->lookType);
  if (!outfitData) {
    return false;
  }
  const IO::ClientItem *mountData =
      (outfit->lookMount > 0) ? clientData->getOutfitData(outfit->lookMount)
                              : nullptr;
  outIsAnimated = isPreviewClientItemAnimated(outfitData) ||
                  isPreviewClientItemAnimated(mountData);

  Rendering::CreaturePartGeometryParams cp{};
  cp.tile_x = worldPos.x;
  cp.tile_y = worldPos.y;
  cp.tile_z = worldPos.z;
  cp.direction = tile.creature_direction;
  cp.elevation = elevationWorldPx;
  cp.anim_global_ms = animTicks ? animTicks->global_ms : 0;
  cp.anim_creature_ms = animTicks ? animTicks->creature_ms : 0;
  cp.show_item_animations = animateItems && animTicks != nullptr;
  cp.show_animations = animateCreatures && animTicks != nullptr;
  cp.zoom = zoom;
  cp.origin_x = originPx.x;
  cp.origin_y = originPx.y;
  cp.scale = scale;
  cp.fluid_mapping = fluidMapping;
  return Rendering::computeOutfitPartRects(*outfit, outfitData, mountData, cp,
                                           dims, outParts);
}

void collectPreviewResolvedParts(
    std::span<const Services::Preview::PreviewTileData> tiles,
    std::span<const PreviewRenderEntry> renderEntries,
    const Services::Preview::PreviewOcclusionScratch *occlusionScratch,
    const Domain::Position &anchorWorldPos, int viewFloor, float zoom,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *technicalItems,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool animateCreatures, const Rendering::SpriteDimensionsResolver &dims,
    std::vector<const Domain::ItemType *> &typeScratch,
    std::vector<Rendering::SpritePartRect> &partScratch,
    PreviewResolvedPartsSnapshot &out) {
  out.clear();
  if (!clientData || renderEntries.empty()) {
    return;
  }

  constexpr float kTs = Config::Rendering::TILE_SIZE;
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const float viewFloorOffset =
      Rendering::FloorIterator::getFloorOffset(viewFloor, viewFloor);

  for (const auto &entry : renderEntries) {
    const float floorShift =
        Rendering::FloorIterator::getFloorOffset(viewFloor, entry.worldPos.z) -
        viewFloorOffset;
    const glm::vec2 tileBasePx(
        static_cast<float>(entry.worldPos.x - anchorWorldPos.x) * kTs -
            floorShift,
        static_cast<float>(entry.worldPos.y - anchorWorldPos.y) * kTs -
            floorShift);

    if (entry.isOccluder) {
      if (!occlusionScratch ||
          entry.index >= occlusionScratch->occluders.size()) {
        continue;
      }
      const auto &occ = occlusionScratch->occluders[entry.index];
      if (!occ.tile) {
        continue;
      }
      float accumElev = 0.0f;
      forEachOccluderTileItem(
          *occ.tile, clientData,
          [&](const Domain::Item *it, const Domain::ItemType *t,
              bool applyElev) {
            if (!isPreviewDrawableOccluderItem(t, clientData, technicalItems)) {
              return;
            }
            const int32_t elevPx =
                applyElev ? static_cast<int32_t>(std::lround(accumElev)) : 0;
            if (Services::Preview::itemOverlapsCoveredCells(
                    *t, occ.worldPos, elevPx, *occlusionScratch)) {
              const auto pItem = makePreviewItemFromDomain(*it);
              const float itemElev =
                  applyElev ? std::min(accumElev, kMaxElev) : 0.0f;
              computePreviewItemPartRects(
                  pItem, *t, occ.worldPos, tileBasePx, itemElev, 1.0f, zoom,
                  map, clientData, animTicks, animateItems, false, false, false,
                  dims, partScratch);
              if (t->frames > 1) {
                out.hasAnimatedItems = true;
              }
              for (const auto &p : partScratch) {
                out.parts.push_back(PreviewResolvedSpritePart{
                    .part = p,
                    .role = Services::Preview::PreviewItemRole::ContextExisting,
                    .isOccluder = true,
                    .isInvalid = false,
                    .isErasePreview = false,
                    .isCreature = false,
                    .isPrimaryFootprint = false,
                });
              }
            }
            if (applyElev && t->elevationPixels() > 0u) {
              accumElev = std::min(
                  kMaxElev,
                  accumElev + static_cast<float>(t->elevationPixels()));
            }
          });
      continue;
    }

    if (entry.index >= tiles.size()) {
      continue;
    }
    const auto &tile = tiles[entry.index];
    if (tile.is_primary_footprint) {
      ++out.primaryTileCount;
    }
    Rendering::ResolvedTileHooks hooks;
    resolvePreviewTileItemsAndHooks(tile, clientData, typeScratch, hooks);

    float accumElev = 0.0f;
    walkPreviewTileLayers(
        tile, typeScratch,
        [&](size_t i, bool applyElev) {
          const auto &item = tile.items[i];
          const Domain::ItemType *itemType = typeScratch[i];
          if (item.itemId == 0 || !itemType) {
            return;
          }
          const bool isAlert =
              tile.is_invalid ||
              item.role == Services::Preview::PreviewItemRole::Doomed;
          const bool isPrimary =
              !isAlert && isPreviewHighlightTargetRole(item.role);
          const auto techInd = UI::Utils::resolveItemIndicator(
              itemType, clientData, technicalItems);
          if (techInd != Core::TileIndicatorType::None) {
            out.solidRects.push_back(PreviewResolvedSolidRect{
                .left = tileBasePx.x,
                .top = tileBasePx.y,
                .width = kTs,
                .height = kTs,
                .role = item.role,
                .isInvalid = tile.is_invalid,
                .isErasePreview = tile.is_erase_preview,
                .isPrimaryFootprint = tile.is_primary_footprint,
            });
            out.hasAnyPrimaryTarget |= isPrimary;
            out.hasAnyAlertTarget |= isAlert;
            return;
          }
          if (itemType->sprite_ids.empty()) {
            return;
          }
          const float itemElev =
              applyElev ? std::min(accumElev + item.elevationOffset, kMaxElev)
                        : 0.0f;
          computePreviewItemPartRects(
              item, *itemType, entry.worldPos, tileBasePx, itemElev, 1.0f, zoom,
              map, clientData, animTicks, animateItems, hooks.hook_south,
              hooks.hook_east, tile.replace_map_hooks, dims, partScratch);
          if (itemType->frames > 1) {
            out.hasAnimatedItems = true;
            if (isPrimary || isAlert) {
              out.hasAnimatedPrimary = true;
            }
          }
          for (const auto &p : partScratch) {
            out.parts.push_back(PreviewResolvedSpritePart{
                .part = p,
                .role = item.role,
                .isOccluder = false,
                .isInvalid = tile.is_invalid,
                .isErasePreview = tile.is_erase_preview,
                .isCreature = false,
                .isPrimaryFootprint = tile.is_primary_footprint,
            });
          }
          if (!partScratch.empty()) {
            out.hasAnyPrimaryTarget |= isPrimary;
            out.hasAnyAlertTarget |= isAlert;
          }
          if (applyElev && itemType->elevationPixels() > 0u) {
            accumElev = std::min(
                kMaxElev,
                accumElev + static_cast<float>(itemType->elevationPixels()));
          }
        },
        [&]() {
          const float creatureElev =
              (tile.items.empty() && !tile.replace_map_hooks && map)
                  ? Services::Preview::computeMapTileElevationPx(
                        map, entry.worldPos, clientData, technicalItems)
                  : std::min(accumElev, kMaxElev);
          bool creatureAnimated = false;
          if (computePreviewCreaturePartRects(
                  tile, entry.worldPos, tileBasePx, creatureElev, 1.0f, zoom,
                  map, clientData, animTicks, animateItems, animateCreatures,
                  dims, partScratch, creatureAnimated)) {
            const bool isAlert =
                tile.is_invalid ||
                tile.creature_role == Services::Preview::PreviewItemRole::Doomed;
            const bool isPrimary =
                !isAlert && isPreviewHighlightTargetRole(tile.creature_role);
            if (creatureAnimated) {
              out.hasAnimatedCreatures = true;
              if (isPrimary || isAlert) {
                out.hasAnimatedPrimary = true;
              }
            }
            for (const auto &p : partScratch) {
              out.parts.push_back(PreviewResolvedSpritePart{
                  .part = p,
                  .role = tile.creature_role,
                  .isOccluder = false,
                  .isInvalid = tile.is_invalid,
                  .isErasePreview = tile.is_erase_preview,
                  .isCreature = true,
                  .isPrimaryFootprint = tile.is_primary_footprint,
              });
            }
            out.hasAnyPrimaryTarget |= isPrimary;
            out.hasAnyAlertTarget |= isAlert;
          }
        });
  }
}

} // namespace MapEditor::Presentation
