#include "Presentation/Overlays/PreviewRenderTraversal.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Rendering/Animation/AnimationTicks.h"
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
    const PreviewHangableHookOptions &hookOpts) {
  Rendering::ResolvedTileHooks hooks;
  if (!itemType.isHangable()) {
    return hooks;
  }
  hooks.hook_south = itemType.visualHookSouth() || hookOpts.previewHookSouth;
  hooks.hook_east = itemType.visualHookEast() || hookOpts.previewHookEast;
  if (!hookOpts.replaceMapHooks && map) {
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
    const Rendering::AnimationTicks *animTicks,
    const PreviewItemPartOptions &partOpts,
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
      itemType, worldPos, map, clientData,
      PreviewHangableHookOptions{
          .previewHookSouth = partOpts.previewHookSouth,
          .previewHookEast = partOpts.previewHookEast,
          .replaceMapHooks = partOpts.replaceMapHooks,
      });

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
  params.show_animations = partOpts.animateItems && animTicks != nullptr;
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

} // namespace MapEditor::Presentation
