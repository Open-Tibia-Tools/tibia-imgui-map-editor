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

// REDUX-WX / OTClient creature HUD sprite displacement:
// - lookItem != 0 -> {0, 0}
// - lookMount != 0 (when registered) -> mount's offset (or {0, 0})
// - otherwise lookType offset (falling back to outfit 128 when unregistered)
[[nodiscard]] inline SpriteDisplacement
resolveSpriteDisplacement(const Domain::Outfit &outfit,
                          const ClientDataService *client_data) {
  if (!client_data || outfit.lookItem != 0) {
    return {0, 0};
  }
  if (outfit.lookMount != 0) {
    if (const IO::ClientItem *mount_data =
            client_data->getOutfitData(outfit.lookMount)) {
      return mount_data->has_offset
                 ? SpriteDisplacement{static_cast<int>(mount_data->offset_x),
                                      static_cast<int>(mount_data->offset_y)}
                 : SpriteDisplacement{0, 0};
    }
  }
  const IO::ClientItem *outfit_data =
      (outfit.lookType != 0) ? client_data->getOutfitData(outfit.lookType)
                             : nullptr;
  if (!outfit_data) {
    outfit_data = client_data->getOutfitData(
        Domain::kDefaultUnknownCreatureOutfit.lookType);
  }
  if (outfit_data && outfit_data->has_offset) {
    return {static_cast<int>(outfit_data->offset_x),
            static_cast<int>(outfit_data->offset_y)};
  }
  return {0, 0};
}

// Local-player HUD displacement matching CreatureRenderer::queueResolvedOutfit:
// - Item disguise (lookType == 0 && lookItem > 0) or missing outfit -> {0, 0}
// - Unmounted or non-mountable outfit (pattern_z <= 1) -> outfit's offset
// - Mounted (lookMount > 0 && pattern_z > 1 && mount_data):
//   mount_offset + outfit_offset. Matches the mount's -2*mount_offset draw
//   shift when mount and outfit share offsets, and preserves the rider's own
//   offset when mount_data has no explicit shift flag.
[[nodiscard]] inline SpriteDisplacement
resolvePlayerHudDisplacement(const Domain::Outfit &outfit,
                             const ClientDataService *client_data) {
  if (!client_data || (outfit.lookType == 0 && outfit.lookItem > 0)) {
    return {0, 0};
  }
  const IO::ClientItem *outfit_data =
      (outfit.lookType > 0) ? client_data->getOutfitData(outfit.lookType)
                            : nullptr;
  if (!outfit_data) {
    return {0, 0};
  }
  SpriteDisplacement disp{};
  if (outfit_data->has_offset) {
    disp.x += static_cast<int>(outfit_data->offset_x);
    disp.y += static_cast<int>(outfit_data->offset_y);
  }
  if (outfit.lookMount > 0) {
    const int pat_z = std::max<int>(
        1, std::max(outfit_data->pattern_z, outfit_data->walk_pattern_z));
    if (pat_z > 1) {
      if (const IO::ClientItem *mount_data =
              client_data->getOutfitData(outfit.lookMount);
          mount_data && mount_data->has_offset) {
        disp.x += static_cast<int>(mount_data->offset_x);
        disp.y += static_cast<int>(mount_data->offset_y);
      }
    }
  }
  return disp;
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
        type && type->hasElevation()) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevation));
    }
  }
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    if (const Domain::ItemType *type = resolveType(item.get());
        type && !type->isOnTop() && type->hasElevation()) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevation));
    }
  }
  return elev;
}

} // namespace MapEditor::Services::CreatureHud
