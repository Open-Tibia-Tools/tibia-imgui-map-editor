#include "Services/Properties/EntityBrushResolver.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/TileBrushMatchers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Utils/AsciiStringUtils.h"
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

[[nodiscard]] std::optional<ResolvedBrushSelection>
makeMatchedItemSelection(IBrush *brush, BrushPickMode mode,
                         const Domain::Item &item) {
  auto sel = makeSelection(brush, mode);
  if (!sel) return std::nullopt;
  if (const uint16_t sid = Helpers::tryGetServerId16(&item); sid != 0u) {
    sel->previewItemId = sid;
    if (const auto *doodad = asBrush<DoodadBrush>(brush)) {
      if (const auto var_idx = doodad->findVariantIndexForItem(sid)) {
        sel->variation = static_cast<int>(*var_idx);
      }
    }
  }
  return sel;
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

void collectGroundBrushesForItem(const Domain::Tile &tile,
                                 const Domain::Item &item, bool is_ground,
                                 const BrushRegistry &registry,
                                 std::vector<ResolvedBrushSelection> &out) {
  if (is_ground) {
    appendUniqueCandidate(out, selectGroundBrush(&registry, tile));
    return;
  }

  std::vector<GroundBrush *> matches;
  auto appendBySid = [&](uint16_t sid) {
    if (sid == 0u) return;
    const auto *md = registry.getBorderItemMetadata(sid);
    const uint32_t tid = md ? md->primaryTemplateId : 0u;
    auto found = registry.getGroundBrushesUsingBorder(tid, sid);
    matches.insert(matches.end(), found.begin(), found.end());
  };

  if (IBrush *owner = resolveNonRawOwnerMut(&item, registry)) {
    if (owner->getType() == BrushType::Border) {
      const auto *bb = static_cast<const BorderBrush *>(owner);
      auto found = registry.getGroundBrushesUsingBorder(bb->getBorderId());
      matches.insert(matches.end(), found.begin(), found.end());
    } else if (owner->getType() == BrushType::Ground) {
      matches.push_back(static_cast<GroundBrush *>(owner));
      appendBySid(Helpers::tryGetServerId16(&item));
    } else if (owner->getType() == BrushType::OptionalBorder) {
      appendBySid(Helpers::tryGetServerId16(&item));
    }
  } else if (const uint16_t sid = Helpers::tryGetServerId16(&item);
             sid != 0u && registry.isRegisteredBorderItem(sid)) {
    appendBySid(sid);
  }

  std::sort(matches.begin(), matches.end(),
            [](const GroundBrush *a, const GroundBrush *b) {
              const int cmp =
                  Utils::compareIgnoreCaseAscii(a->getName(), b->getName());
              return cmp != 0 ? (cmp < 0)
                              : (a->getName() != b->getName()
                                     ? a->getName() < b->getName()
                                     : a < b);
            });
  matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
  for (GroundBrush *gb : matches) {
    appendUniqueCandidate(out, makeSelection(gb, BrushPickMode::Ground));
  }
}

void collectBorderBrushesForItem(const Domain::Item &item, bool is_ground,
                                 const BrushRegistry &registry,
                                 std::vector<ResolvedBrushSelection> &out) {
  if (is_ground) return;
  if (IBrush *owner = resolveNonRawOwnerMut(&item, registry)) {
    if (owner->getType() == BrushType::Border) {
      appendUniqueCandidate(
          out, makeMatchedItemSelection(owner, BrushPickMode::Border, item));
      return;
    }
    if (owner->getType() != BrushType::Ground &&
        owner->getType() != BrushType::OptionalBorder) {
      return;
    }
  }

  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) return;
  if (const auto *md = registry.getBorderItemMetadata(sid);
      md && md->primaryTemplateId != 0u) {
    if (auto *bb = registry.getBorderBrush(md->primaryTemplateId)) {
      appendUniqueCandidate(
          out, makeMatchedItemSelection(bb, BrushPickMode::Border, item));
    }
  }
  for (IBrush *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == BrushType::Border) {
      appendUniqueCandidate(
          out, makeMatchedItemSelection(brush, BrushPickMode::Border, item));
    }
  }
}

void collectTypedItemBrushes(const Domain::Item &item, bool is_ground,
                             BrushType type, BrushPickMode mode,
                             const BrushRegistry &registry,
                             std::vector<ResolvedBrushSelection> &out) {
  if (is_ground && type != BrushType::Doodad) {
    if (item.getOwnerBrushId() != InvalidBrushId) {
      if (IBrush *owner = registry.getBrushById(item.getOwnerBrushId());
          owner && owner->getType() == type) {
        appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item));
      }
    }
    return;
  }

  if (type == BrushType::Carpet || type == BrushType::Table) {
    if (IBrush *owner = resolveNonRawOwnerMut(&item, registry)) {
      if (owner->getType() == type) {
        appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item));
      }
      return;
    }
    const uint16_t sid = Helpers::tryGetServerId16(&item);
    if (sid == 0u ||
        (type == BrushType::Carpet && registry.isRegisteredBorderItem(sid))) {
      return;
    }
    for (IBrush *brush : registry.getRegisteredBrushesForItem(sid)) {
      if (brush && brush->getType() == type) {
        appendUniqueCandidate(out, makeMatchedItemSelection(brush, mode, item));
      }
    }
    return;
  }

  if (const BrushId owner_id = item.getOwnerBrushId();
      owner_id != InvalidBrushId) {
    IBrush *owner = registry.getBrushById(owner_id);
    if (owner && owner->getType() == type) {
      appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item));
      return;
    }
    if (resolveNonRawOwnerMut(&item, registry) != nullptr) {
      return;
    }
  }

  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) return;
  for (IBrush *brush : registry.getBrushesForItem(sid)) {
    if (brush && brush->getType() == type) {
      appendUniqueCandidate(out, makeMatchedItemSelection(brush, mode, item));
    }
  }
}

void collectDoorBrushesForItem(const Domain::Tile &tile,
                               const Domain::Item &item, bool is_ground,
                               const BrushRegistry *registry,
                               const BrushController *brush_controller,
                               std::vector<ResolvedBrushSelection> &out) {
  if (is_ground) return;
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (registry && item.getOwnerBrushId() != InvalidBrushId) {
    if (auto sel = selectBrushById(registry, item.getOwnerBrushId(),
                                   BrushPickMode::Door);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      if (sid != 0u) sel->previewItemId = sid;
      appendUniqueCandidate(out, std::move(sel));
    }
  }

  const DoorType door_type = getDoorTypeForItem(item, registry);
  if (door_type == DoorType::Undefined) return;

  if (brush_controller) {
    if (auto sel = brush_controller->resolveBrushFromTile(
            tile, BrushPickMode::Door, &item);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      if (sid != 0u) sel->previewItemId = sid;
      appendUniqueCandidate(out, std::move(sel));
      return;
    }
  }
  if (registry) {
    for (IBrush *brush : registry->getAllBrushes()) {
      if (const auto *door = asBrush<DoorBrush>(brush);
          door && door->getDoorType() == door_type) {
        auto sel = makeSelection(brush, BrushPickMode::Door);
        if (sel && sid != 0u) sel->previewItemId = sid;
        appendUniqueCandidate(out, std::move(sel));
        return;
      }
    }
  }
}

} // namespace

std::optional<ResolvedBrushSelection>
resolveRawBrushSelection(const Domain::Item &item) {
  if (item.isInvalidOtbmItem()) {
    return std::nullopt;
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) {
    return std::nullopt;
  }
  return ResolvedBrushSelection{
      .mode = BrushPickMode::Raw,
      .displayName = "RAW Item",
      .rawItemId = sid,
      .previewItemId = sid,
  };
}

EntityBrushGroup resolveItemBrushesForMode(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    BrushPickMode mode, const BrushRegistry *brushes,
    const BrushController *brush_controller) {
  EntityBrushGroup group{.mode = mode};
  if (mode == BrushPickMode::Raw) {
    appendUniqueCandidate(group.candidates, resolveRawBrushSelection(item));
    return group;
  }

  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  switch (mode) {
  case BrushPickMode::Ground:
    if (reg) collectGroundBrushesForItem(tile, item, is_ground, *reg, group.candidates);
    break;
  case BrushPickMode::Wall:
    if (reg) collectTypedItemBrushes(item, is_ground, BrushType::Wall, mode, *reg, group.candidates);
    break;
  case BrushPickMode::WallDecoration:
    if (reg) collectTypedItemBrushes(item, is_ground, BrushType::WallDecoration, mode, *reg, group.candidates);
    break;
  case BrushPickMode::Doodad:
    if (reg) collectTypedItemBrushes(item, is_ground, BrushType::Doodad, mode, *reg, group.candidates);
    break;
  case BrushPickMode::Carpet:
    if (reg) collectTypedItemBrushes(item, is_ground, BrushType::Carpet, mode, *reg, group.candidates);
    break;
  case BrushPickMode::Table:
    if (reg) collectTypedItemBrushes(item, is_ground, BrushType::Table, mode, *reg, group.candidates);
    break;
  case BrushPickMode::Border:
    if (reg) collectBorderBrushesForItem(item, is_ground, *reg, group.candidates);
    break;
  case BrushPickMode::Door:
    collectDoorBrushesForItem(tile, item, is_ground, reg, brush_controller, group.candidates);
    break;
  default:
    break;
  }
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
    if (IBrush *b = reg->getBrushForCreature(creature.name, creature.is_npc)) {
      return makeSelection(b, BrushPickMode::Creature);
    }
    if (IBrush *b = reg->getBrushForCreatureAny(creature.name)) {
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
    for (IBrush *b : reg->getAllBrushes()) {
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
