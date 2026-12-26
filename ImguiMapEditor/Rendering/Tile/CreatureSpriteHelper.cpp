#include "Rendering/Tile/CreatureSpriteHelper.h"
#include "Domain/CreatureType.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>

namespace MapEditor::Rendering {

CreatureSpriteHelper::CreatureSpriteHelper(
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager)
    : client_data_(client_data), sprite_manager_(sprite_manager) {}

Texture *
CreatureSpriteHelper::getThumbnail(const std::string &creature_name) const {
  if (!isValid() || creature_name.empty()) {
    return nullptr;
  }
  const Domain::CreatureType *ct = client_data_->findCreatureTypeAnyKind(creature_name);
  const Domain::Outfit base = ct ? ct->outfit : Domain::Outfit{};
  const bool is_npc = ct ? ct->is_npc : false;
  return getThumbnail(
      client_data_->resolveCreatureDisplayOutfit(base, creature_name, is_npc));
}

Texture *CreatureSpriteHelper::getThumbnail(const Domain::Outfit &outfit) const {
  if (!isValid()) {
    return nullptr;
  }
  const Domain::Outfit effective =
      client_data_->resolveCreatureDisplayOutfit(outfit, {}, false);
  if (!Domain::hasAppearance(effective)) {
    return nullptr;
  }
  auto &factory = sprite_manager_->getUiSpriteFactory();
  if (effective.lookType == 0) {
    if (effective.lookItem > 0) {
      const auto *item_type = client_data_->getItemTypeByServerId(
          static_cast<uint16_t>(effective.lookItem));
      if (!item_type) {
        item_type = client_data_->getItemTypeByClientId(
            static_cast<uint16_t>(effective.lookItem));
      }
      return factory.getItemTexture(item_type, std::nullopt, 0);
    }
    return nullptr;
  }
  const IO::ClientItem *outfit_data = getOutfitData(effective.lookType);
  if (!outfit_data) {
    return nullptr;
  }
  const IO::ClientItem *mount_data =
      (effective.lookMount > 0) ? getOutfitData(effective.lookMount) : nullptr;
  return factory.getOutfitTexture(outfit_data, effective, 2, 0, false,
                                  mount_data, 0, false);
}

float CreatureSpriteHelper::getRecommendedSize(
    const std::string &creature_name) const {
  if (!client_data_ || creature_name.empty()) {
    return 32.0f;
  }
  const Domain::CreatureType *ct = client_data_->findCreatureTypeAnyKind(creature_name);
  const Domain::Outfit base = ct ? ct->outfit : Domain::Outfit{};
  const bool is_npc = ct ? ct->is_npc : false;
  return getRecommendedSize(
      client_data_->resolveCreatureDisplayOutfit(base, creature_name, is_npc));
}

float CreatureSpriteHelper::getRecommendedSize(
    const Domain::Outfit &outfit) const {
  if (!client_data_ || !sprite_manager_) {
    return 32.0f;
  }
  Texture *tex = getThumbnail(outfit);
  if (tex && tex->isValid()) {
    return static_cast<float>(std::max(tex->getWidth(), tex->getHeight()));
  }
  if (const IO::ClientItem *od = getOutfitData(outfit.lookType)) {
    return static_cast<float>(std::max(od->width, od->height) * 32);
  }
  return 32.0f;
}

const IO::ClientItem *
CreatureSpriteHelper::getOutfitData(uint16_t look_type) const {
  if (!client_data_ || look_type == 0) {
    return nullptr;
  }
  return client_data_->getOutfitData(look_type);
}

} // namespace MapEditor::Rendering
