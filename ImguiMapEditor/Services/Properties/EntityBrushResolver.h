#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include <cstddef>
#include <optional>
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

namespace Services::Properties {

struct EntityBrushGroup {
  Brushes::BrushPickMode mode = Brushes::BrushPickMode::Smart;
  std::vector<Brushes::ResolvedBrushSelection> candidates;
  size_t primary_index = 0;

  [[nodiscard]] bool empty() const noexcept { return candidates.empty(); }
  [[nodiscard]] size_t size() const noexcept { return candidates.size(); }
  [[nodiscard]] size_t resolvedPrimaryIndex() const noexcept {
    return primary_index < candidates.size() ? primary_index : 0u;
  }
  [[nodiscard]] const Brushes::ResolvedBrushSelection *
  primary() const noexcept {
    return candidates.empty() ? nullptr : &candidates[resolvedPrimaryIndex()];
  }
};

/**
 * Canonical, UI-free brush-candidate resolver for items (Ground, Wall,
 * WallDecoration, Doodad, Carpet, Border, Table, Door, RAW), creatures,
 * and spawns via Brushes::BrushRegistry.
 */
namespace EntityBrushResolver {

[[nodiscard]] std::optional<Brushes::ResolvedBrushSelection>
resolveRawBrushSelection(const Domain::Item &item);

[[nodiscard]] EntityBrushGroup resolveItemBrushesForMode(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    Brushes::BrushPickMode mode, const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr);

[[nodiscard]] std::vector<EntityBrushGroup> resolveItemBrushGroups(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr,
    bool include_raw = false);

[[nodiscard]] EntityBrushGroup resolveTileBrushesForMode(
    const Domain::Tile &tile, Brushes::BrushPickMode mode,
    const Domain::Item *preferred_item, const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr);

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
    const Brushes::BrushRegistry *brushes,
    const Brushes::BrushController *brush_controller = nullptr,
    const Domain::Position &pos = {});

} // namespace EntityBrushResolver
} // namespace Services::Properties
} // namespace MapEditor
