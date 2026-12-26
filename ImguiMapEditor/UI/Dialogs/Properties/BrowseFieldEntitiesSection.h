#pragma once

#include "Domain/Position.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::BrowseFieldEntitiesSection {

struct Context {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
};

// Estimates preferred child-region height for the always-visible
// "Tile Entities & Markers" section, capped by max_height.
[[nodiscard]] float estimatePreferredHeight(const Context &ctx,
                                            float max_height) noexcept;

// Renders the always-visible "Tile Entities & Markers" section below the item
// stack. Emits Creature/Spawn property or delete actions into `action`.
void render(const Context &ctx, float child_height, BrowseFieldAction &action);

} // namespace UI::BrowseFieldEntitiesSection
} // namespace MapEditor
