#pragma once

#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Services/ClientDataService.h"
#include <algorithm>

namespace MapEditor::Services::CreatureHud {

struct SpriteDisplacement {
  int x = 0;
  int y = 0;

  constexpr bool operator==(const SpriteDisplacement &) const noexcept =
      default;
};

[[nodiscard]] inline bool
resolveEffectiveIsNpc(const Domain::Creature &creature,
                      const ClientDataService *client_data) {
  if (creature.is_npc) {
    return true;
  }
  if (client_data && !client_data->getCreatureType(creature.name, false) &&
      client_data->getCreatureType(creature.name, true) != nullptr) {
    return true;
  }
  return false;
}

[[nodiscard]] inline Domain::Outfit
resolveDisplayOutfit(const Domain::Creature &creature,
                     const ClientDataService *client_data) {
  if (!client_data) {
    return Domain::hasAppearance(creature.outfit)
               ? creature.outfit
               : Domain::kDefaultUnknownCreatureOutfit;
  }
  const bool effective_is_npc = resolveEffectiveIsNpc(creature, client_data);
  return client_data->resolveCreatureDisplayOutfit(
      creature.outfit, creature.name, effective_is_npc);
}

// Resolves HUD sprite displacement matching CreatureRenderer::queueResolvedOutfit
// and REDUX-WX creature_drawer:
// - lookItem != 0 -> {0, 0}
// - unregistered / zero lookType -> Amendment A4 fallback to outfit 128 offset
//   (never applying lookMount)
// - mounted (lookMount != 0 && pattern_z > 1 && mount_data exists) -> mount's
//   offset (or {0, 0} when !mount_data->has_offset); outfit_offset cancels out
//   in CreatureRenderer (mount at shifted - 2*mount, rider at shifted - mount)
// - otherwise -> outfit's offset (or {0, 0})
[[nodiscard]] inline SpriteDisplacement
resolveSpriteDisplacement(const Domain::Outfit &outfit,
                          const ClientDataService *client_data) {
  if (!client_data || outfit.lookItem != 0) {
    return {0, 0};
  }
  const IO::ClientItem *outfit_data =
      (outfit.lookType != 0) ? client_data->getOutfitData(outfit.lookType)
                             : nullptr;
  if (!outfit_data) {
    const IO::ClientItem *fallback = client_data->getOutfitData(
        Domain::kDefaultUnknownCreatureOutfit.lookType);
    if (fallback && fallback->has_offset) {
      return {static_cast<int>(fallback->offset_x),
              static_cast<int>(fallback->offset_y)};
    }
    return {0, 0};
  }
  if (outfit.lookMount != 0) {
    const int pat_z = std::max<int>(
        1, std::max(outfit_data->pattern_z, outfit_data->walk_pattern_z));
    if (pat_z > 1) {
      if (const IO::ClientItem *mount_data =
              client_data->getOutfitData(outfit.lookMount)) {
        return mount_data->has_offset
                   ? SpriteDisplacement{static_cast<int>(mount_data->offset_x),
                                        static_cast<int>(mount_data->offset_y)}
                   : SpriteDisplacement{0, 0};
      }
    }
  }
  if (outfit_data->has_offset) {
    return {static_cast<int>(outfit_data->offset_x),
            static_cast<int>(outfit_data->offset_y)};
  }
  return {0, 0};
}

[[nodiscard]] inline float
computeTileElevationPx(const Domain::Tile &tile,
                       const ClientDataService *client_data) {
  float elev = 0.0f;
  auto resolveType = [client_data](const Domain::Item *item) {
    const Domain::ItemType *type = item->getType();
    if (!type && client_data) {
      type = client_data->getItemTypeByServerId(item->getServerId());
    }
    return type;
  };

  if (const Domain::Item *ground = tile.getGround()) {
    if (const Domain::ItemType *type = resolveType(ground);
        type && type->elevationPixels() > 0u) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevationPixels()));
    }
  }
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    if (const Domain::ItemType *type = resolveType(item.get());
        type && !type->isOnTop() && type->elevationPixels() > 0u) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevationPixels()));
    }
  }
  return elev;
}

} // namespace MapEditor::Services::CreatureHud
