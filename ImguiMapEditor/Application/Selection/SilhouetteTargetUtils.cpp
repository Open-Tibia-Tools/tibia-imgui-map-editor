#include "Application/Selection/SilhouetteTargetUtils.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/Creature.h"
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

namespace MapEditor::AppLogic {

bool hasAnimatedClientItem(const IO::ClientItem *data) noexcept {
  return data != nullptr &&
         (data->frames > 1 || data->idle_frames > 1 || data->walk_frames > 1);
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

bool isCreatureAnimatedOnTile(
    const Domain::Tile &tile, const Services::ClientDataService *client_data,
    bool animate_items, bool animate_creatures, float safe_zoom) noexcept {
  const Domain::Creature *creature = tile.getCreature();
  if (!creature || !client_data) {
    return false;
  }
  const Domain::Outfit outfit = client_data->resolveCreatureDisplayOutfit(
      creature->outfit, creature->name, creature->is_npc);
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

} // namespace MapEditor::AppLogic
