#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
struct Creature;
class Item;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
} // namespace Services

namespace UI::BrowseFieldContextMenu {

struct ItemBrushCandidate {
  Brushes::ResolvedBrushSelection selection;
  std::string display_name;
};

struct ItemBrushGroup {
  const char *label = nullptr;
  const char *icon = nullptr;
  Brushes::BrushPickMode mode = Brushes::BrushPickMode::Smart;
  std::vector<ItemBrushCandidate> candidates;
};

/**
 * Resolves all brush groups matching a single specific item on `tile`
 * (Ground, Wall, Wall Decoration, Doodad, Carpet, Border, Table, Door),
 * mirroring MapContextMenuItems.cpp rules scoped strictly to `item`.
 */
[[nodiscard]] std::vector<ItemBrushGroup> resolveItemBrushGroups(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr,
    const Services::ClientDataService *client_data = nullptr);

[[nodiscard]] std::optional<Brushes::ResolvedBrushSelection>
resolveCreatureBrushSelection(
    const Domain::Tile &tile, const Domain::Creature &creature,
    const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr);

[[nodiscard]] std::optional<Brushes::ResolvedBrushSelection>
resolveSpawnBrushSelection(
    const Domain::Tile &tile, const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr);

[[nodiscard]] std::optional<bool> queryItemDoorOpenState(
    const Domain::Tile *tile, const Domain::Item &item,
    const Brushes::BrushController *brush_controller,
    const Brushes::BrushRegistry *registry, const Domain::Position &pos);

} // namespace UI::BrowseFieldContextMenu
} // namespace MapEditor
