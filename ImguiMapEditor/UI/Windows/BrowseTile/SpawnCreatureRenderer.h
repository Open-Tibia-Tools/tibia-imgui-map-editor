#pragma once

#include "Domain/Tile.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>

namespace MapEditor {

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace UI::BrowseTile {

enum class SpawnCreatureActionKind : uint8_t {
  None = 0,
  SelectSpawn,
  SelectCreature,
  OpenSpawnProperties,
  OpenCreatureProperties,
  DeleteSpawn,
  DeleteCreature,
};

class SpawnCreatureRenderer {
public:
  SpawnCreatureRenderer(Services::SpriteManager *sprite_manager,
                        Services::ClientDataService *client_data);

  void setContext(Services::SpriteManager *sprite_manager,
                  Services::ClientDataService *client_data);

  [[nodiscard]] SpawnCreatureActionKind
  render(const Domain::Tile *current_tile,
         Services::Properties::PropertyTargetKind selected_kind,
         bool can_edit_properties, bool can_delete);

private:
  Services::SpriteManager *sprite_manager_ = nullptr;
  Services::ClientDataService *client_data_ = nullptr;
};

} // namespace UI::BrowseTile
} // namespace MapEditor
