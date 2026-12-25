#pragma once

#include "Domain/Outfit.h"
#include <cstdint>
#include <string>

namespace MapEditor {

namespace IO {
struct DatItemFragment;
using ClientItem = DatItemFragment;
} // namespace IO

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace Rendering {
class Texture;

/**
 * Helper for UI creature thumbnail resolution via UiSpriteFactory.
 */
class CreatureSpriteHelper {
public:
  CreatureSpriteHelper(Services::ClientDataService *client_data,
                       Services::SpriteManager *sprite_manager);

  Texture *getThumbnail(const std::string &creature_name) const;
  Texture *getThumbnail(const Domain::Outfit &outfit) const;

  float getRecommendedSize(const std::string &creature_name) const;
  float getRecommendedSize(const Domain::Outfit &outfit) const;

  const IO::ClientItem *getOutfitData(uint16_t look_type) const;
  bool isValid() const {
    return client_data_ != nullptr && sprite_manager_ != nullptr;
  }

private:
  Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
