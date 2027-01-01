#include "Services/Properties/EntityBrushResolver.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/TileBrushCandidateCollector.h"
#include "Brushes/TileBrushMatchers.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <utility>

namespace MapEditor::Services::Properties::EntityBrushResolver {

namespace {

using namespace Brushes;
using namespace Brushes::TileBrushMatchers;

[[nodiscard]] const BrushRegistry *
resolveRegistry(const BrushRegistry *brushes,
                const BrushController *brush_controller) noexcept {
  if (brushes) return brushes;
  return brush_controller ? brush_controller->getBrushRegistry() : nullptr;
}

void appendUniqueCandidate(std::vector<ResolvedBrushSelection> &out,
                           std::optional<ResolvedBrushSelection> sel) {
  if (!sel || !sel->isValid()) return;
  const bool dup = std::ranges::any_of(
      out, [&](const ResolvedBrushSelection &entry) noexcept {
        return entry.brush == sel->brush && entry.rawItemId == sel->rawItemId;
      });
  if (!dup) {
    out.push_back(std::move(*sel));
  }
}

} // namespace

std::optional<ResolvedBrushSelection>
resolveRawBrushSelection(const Domain::Item &item) {
  return makeRawItemBrushSelection(item);
}

EntityBrushGroup resolveItemBrushesForMode(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    BrushPickMode mode, const BrushRegistry *brushes,
    const BrushController *brush_controller) {
  EntityBrushGroup group{.mode = mode};
  const ItemBrushCandidateContext ctx{
      .registry = resolveRegistry(brushes, brush_controller),
      .builtins =
          brush_controller ? brush_controller->getBuiltinBrushSet() : nullptr,
      .allowRegistryDoorFallback = true,
  };
  collectItemBrushCandidates(ctx, tile, item, is_ground, mode,
                             group.candidates);
  return group;
}

std::vector<EntityBrushGroup> resolveItemBrushGroups(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const BrushRegistry *brushes, const BrushController *brush_controller,
    bool include_raw) {
  std::vector<EntityBrushGroup> groups;
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  if (!reg && !brush_controller && !include_raw) {
    return groups;
  }

  auto tryAppend = [&](BrushPickMode mode) {
    EntityBrushGroup group =
        resolveItemBrushesForMode(tile, item, is_ground, mode, reg, brush_controller);
    if (!group.empty()) {
      groups.push_back(std::move(group));
    }
  };

  if (include_raw) {
    tryAppend(BrushPickMode::Raw);
  }
  if (reg || brush_controller) {
    constexpr std::array<BrushPickMode, 8> kOrderedModes{
        BrushPickMode::Ground,   BrushPickMode::Wall,
        BrushPickMode::WallDecoration, BrushPickMode::Doodad,
        BrushPickMode::Carpet,   BrushPickMode::Table,
        BrushPickMode::Border,   BrushPickMode::Door,
    };
    for (const BrushPickMode mode : kOrderedModes) {
      tryAppend(mode);
    }
  }
  return groups;
}

EntityBrushGroup resolveTileBrushesForMode(
    const Domain::Tile &tile, BrushPickMode mode,
    const Domain::Item *preferred_item, const BrushRegistry *brushes,
    const BrushController *brush_controller) {
  if (brush_controller) {
    BrushCandidateList resolved =
        brush_controller->resolveBrushesFromTile(tile, mode, preferred_item);
    return EntityBrushGroup{
        .mode = mode,
        .candidates = std::move(resolved.candidates),
        .primary_index = resolved.primaryIndex,
    };
  }

  EntityBrushGroup group{.mode = mode};
  if (mode == BrushPickMode::Creature) {
    if (const Domain::Creature *creature = tile.getCreature()) {
      appendUniqueCandidate(
          group.candidates,
          resolveCreatureBrushSelection(tile, *creature, brushes, nullptr));
    }
    return group;
  }
  if (mode == BrushPickMode::Spawn) {
    if (tile.hasSpawn()) {
      appendUniqueCandidate(group.candidates,
                            resolveSpawnBrushSelection(tile, brushes, nullptr));
    }
    return group;
  }

  const Domain::Item *item = preferred_item;
  if (!item) {
    item = !tile.getItems().empty() ? tile.getItems().back().get()
                                    : tile.getGround();
  }
  if (!item) {
    return group;
  }
  const bool is_ground = (item == tile.getGround());
  return resolveItemBrushesForMode(tile, *item, is_ground, mode, brushes,
                                   nullptr);
}

std::optional<ResolvedBrushSelection> resolveCreatureBrushSelection(
    const Domain::Tile &tile, const Domain::Creature &creature,
    const BrushRegistry *brushes, const BrushController *brush_controller) {
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  const Core::BrushId storedId = tile.getCreatureBrushId(creature.is_npc);
  if (reg && storedId != InvalidBrushId) {
    if (auto sel = selectBrushById(reg, storedId, BrushPickMode::Creature)) {
      return sel;
    }
  }
  if (reg && !creature.name.empty()) {
    if (const IBrush *b = reg->getBrushForCreature(creature.name, creature.is_npc)) {
      return makeSelection(b, BrushPickMode::Creature);
    }
    if (const IBrush *b = reg->getBrushForCreatureAny(creature.name)) {
      return makeSelection(b, BrushPickMode::Creature);
    }
  }
  if (brush_controller) {
    if (auto sel = brush_controller->resolveBrushFromTile(
            tile, BrushPickMode::Creature)) {
      return sel;
    }
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
resolveSpawnBrushSelection(const Domain::Tile &tile,
                           const BrushRegistry *brushes,
                           const BrushController *brush_controller) {
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  const bool npcOnly = tile.hasSpawn() && tile.getSpawn()->isNpcOnly();
  const Core::BrushId storedId =
      npcOnly ? tile.getNpcSpawnBrushId() : tile.getSpawnBrushId();
  if (reg && storedId != InvalidBrushId) {
    if (auto sel = selectBrushById(reg, storedId, BrushPickMode::Spawn)) {
      return sel;
    }
  }
  if (brush_controller) {
    if (auto sel =
            brush_controller->resolveBrushFromTile(tile, BrushPickMode::Spawn)) {
      return sel;
    }
  }
  if (reg) {
    for (const IBrush *b : reg->getAllBrushes()) {
      if (b && b->getType() == BrushType::Spawn) {
        return makeSelection(b, BrushPickMode::Spawn);
      }
    }
  }
  return std::nullopt;
}

std::optional<bool> queryItemDoorOpenState(
    const Domain::Tile *tile, const Domain::Item &item,
    const BrushRegistry *brushes, const BrushController *brush_controller,
    const Domain::Position &pos) {
  if (!tile) return std::nullopt;
  const Domain::Position query_pos = pos.isValid() ? pos : tile->getPosition();
  if (brush_controller) {
    if (const auto open = brush_controller->getDoorOpenStateAt(query_pos, &item);
        open.has_value()) {
      return open;
    }
  }
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (!reg || sid == 0u) return std::nullopt;
  const auto resolved = resolveDoorTarget(tile, reg, &item);
  if (!resolved.wallBrush || resolved.item != &item) return std::nullopt;
  if (const auto door = resolved.wallBrush->findDoorForItem(sid)) {
    return door->isOpen;
  }
  return std::nullopt;
}

} // namespace MapEditor::Services::Properties::EntityBrushResolver
