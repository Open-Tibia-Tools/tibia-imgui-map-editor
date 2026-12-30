#pragma once

#include "Domain/Position.h"
#include "UI/Widgets/Properties/TileStackTypes.h"
#include <cstddef>
#include <imgui.h>
#include <string>

namespace MapEditor::Domain {
struct Creature;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
struct Spawn;
} // namespace MapEditor::Domain

namespace MapEditor::UI::Properties::TileStackContextMenu {

struct ItemRowContextMenuOptions {
  bool is_ground = false;
  bool can_move_up = false;
  bool can_move_down = false;
};

void renderItemRowContextMenu(const Domain::Item &item,
                              const Domain::ItemType *type, size_t stack_index,
                              const ItemRowContextMenuOptions &opts,
                              const TileStackRenderContext &ctx,
                              ImGuiID &pressed_submenu_header_id,
                              TileStackAction &action);

void renderCreatureContextMenu(const Domain::Creature &creature,
                               const TileStackRenderContext &ctx,
                               TileStackAction &action);

void renderSpawnContextMenu(const Domain::Spawn &spawn,
                            const TileStackRenderContext &ctx,
                            TileStackAction &action);

void renderMarkerContextMenu(const char *name_status_subject,
                             const std::string &name,
                             const Domain::Position &tile_pos,
                             TileStackAction &action);

} // namespace MapEditor::UI::Properties::TileStackContextMenu
