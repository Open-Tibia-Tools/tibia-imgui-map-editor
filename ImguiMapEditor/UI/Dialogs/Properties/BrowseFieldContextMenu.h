#pragma once

#include "Domain/Position.h"
#include "UI/Dialogs/Properties/BrowseFieldBrushResolver.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include <cstddef>
#include <imgui.h>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
struct Creature;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
struct Spawn;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::BrowseFieldContextMenu {

struct EntityMenuContext {
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
};

void renderItemRowContextMenu(
    const Domain::Item &item, const Domain::ItemType *type, size_t stack_index,
    bool is_ground, bool can_move_up, bool can_move_down,
    const BrowseFieldDialog::RenderContext &ctx,
    ImGuiID &pressed_submenu_header_id, BrowseFieldAction &action);

void renderCreatureContextMenu(const Domain::Creature &creature,
                               const EntityMenuContext &ctx,
                               BrowseFieldAction &action);

void renderSpawnContextMenu(const Domain::Spawn &spawn,
                            const EntityMenuContext &ctx,
                            BrowseFieldAction &action);

void renderMarkerContextMenu(const char *name_toast_subject,
                             const std::string &name,
                             const Domain::Position &tile_pos,
                             BrowseFieldAction &action);

} // namespace UI::BrowseFieldContextMenu
} // namespace MapEditor
