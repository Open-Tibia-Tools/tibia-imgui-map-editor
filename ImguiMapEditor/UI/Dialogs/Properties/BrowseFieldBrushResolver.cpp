#include "UI/Dialogs/Properties/BrowseFieldBrushResolver.h"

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
#include "Services/ClientDataService.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace MapEditor::UI::BrowseFieldContextMenu {

namespace {

using namespace Brushes;
using namespace Brushes::TileBrushMatchers;

[[nodiscard]] uint16_t safeServerId(const Domain::Item &item) noexcept {
  const uint32_t sid = item.getServerId();
  return (sid > 0u && sid <= 0xFFFFu) ? static_cast<uint16_t>(sid)
                                      : uint16_t{0};
}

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

void appendUniqueCandidate(std::vector<ItemBrushCandidate> &out,
                           std::optional<ResolvedBrushSelection> sel,
                           const BrushRegistry *registry,
                           const Services::ClientDataService *client_data) {
  if (!sel || !sel->isValid()) return;
  const bool dup = std::ranges::any_of(
      out, [&](const ItemBrushCandidate &e) noexcept {
        return e.selection.brush == sel->brush &&
               e.selection.rawItemId == sel->rawItemId;
      });
  if (dup) return;

  std::string name;
  if (sel->brush) {
    const auto meta =
        UI::resolveBrushDisplayMeta(sel->brush, registry, client_data);
    name = meta.displayName.empty() ? sel->brush->getName() : meta.displayName;
  } else {
    name = sel->displayName;
  }
  out.push_back(ItemBrushCandidate{.selection = std::move(*sel),
                                   .display_name = std::move(name)});
}

void collectGroundBrushesForSingleItem(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const BrushRegistry &registry,
    const Services::ClientDataService *client_data,
    std::vector<ItemBrushCandidate> &out) {
  if (is_ground) {
    appendUniqueCandidate(out, selectGroundBrush(&registry, tile), &registry,
                          client_data);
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
              const int cmp = MapEditor::Utils::compareIgnoreCaseAscii(
                  a->getName(), b->getName());
              return cmp != 0 ? (cmp < 0)
                              : (a->getName() != b->getName()
                                     ? a->getName() < b->getName()
                                     : a < b);
            });
  matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
  for (GroundBrush *gb : matches) {
    appendUniqueCandidate(out, makeSelection(gb, BrushPickMode::Ground),
                          &registry, client_data);
  }
}

void collectBorderBrushesForSingleItem(
    const Domain::Item &item, bool is_ground, const BrushRegistry &registry,
    const Services::ClientDataService *client_data,
    std::vector<ItemBrushCandidate> &out) {
  if (is_ground) return;
  if (IBrush *owner = resolveNonRawOwnerMut(&item, registry)) {
    if (owner->getType() == BrushType::Border) {
      appendUniqueCandidate(
          out, makeMatchedItemSelection(owner, BrushPickMode::Border, item),
          &registry, client_data);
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
          out, makeMatchedItemSelection(bb, BrushPickMode::Border, item),
          &registry, client_data);
    }
  }
  for (IBrush *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == BrushType::Border) {
      appendUniqueCandidate(
          out, makeMatchedItemSelection(brush, BrushPickMode::Border, item),
          &registry, client_data);
    }
  }
}

void collectTypedItemBrushes(const Domain::Item &item, bool is_ground,
                             BrushType type, BrushPickMode mode,
                             const BrushRegistry &registry,
                             const Services::ClientDataService *client_data,
                             std::vector<ItemBrushCandidate> &out) {
  if (is_ground && type != BrushType::Doodad) {
    if (item.getOwnerBrushId() != InvalidBrushId) {
      if (IBrush *owner = registry.getBrushById(item.getOwnerBrushId());
          owner && owner->getType() == type) {
        appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item),
                              &registry, client_data);
      }
    }
    return;
  }

  if (type == BrushType::Carpet || type == BrushType::Table) {
    if (IBrush *owner = resolveNonRawOwnerMut(&item, registry)) {
      if (owner->getType() == type) {
        appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item),
                              &registry, client_data);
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
        appendUniqueCandidate(out, makeMatchedItemSelection(brush, mode, item),
                              &registry, client_data);
      }
    }
    return;
  }

  if (const BrushId owner_id = item.getOwnerBrushId();
      owner_id != InvalidBrushId) {
    IBrush *owner = registry.getBrushById(owner_id);
    if (owner && owner->getType() == type) {
      appendUniqueCandidate(out, makeMatchedItemSelection(owner, mode, item),
                            &registry, client_data);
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
      appendUniqueCandidate(out, makeMatchedItemSelection(brush, mode, item),
                            &registry, client_data);
    }
  }
}

void collectDoorBrushesForSingleItem(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const BrushRegistry *registry, const BrushController *brush_controller,
    const Services::ClientDataService *client_data,
    std::vector<ItemBrushCandidate> &out) {
  if (is_ground) return;
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (registry && item.getOwnerBrushId() != InvalidBrushId) {
    if (auto sel = selectBrushById(registry, item.getOwnerBrushId(),
                                   BrushPickMode::Door);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      if (sid != 0u) sel->previewItemId = sid;
      appendUniqueCandidate(out, std::move(sel), registry, client_data);
    }
  }

  const DoorType door_type = getDoorTypeForItem(item, registry);
  if (door_type == DoorType::Undefined) return;

  if (brush_controller) {
    if (auto sel = brush_controller->resolveBrushFromTile(
            tile, BrushPickMode::Door, &item);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      if (sid != 0u) sel->previewItemId = sid;
      appendUniqueCandidate(out, std::move(sel), registry, client_data);
      return;
    }
  }
  if (registry) {
    for (IBrush *brush : registry->getAllBrushes()) {
      if (const auto *door = asBrush<DoorBrush>(brush);
          door && door->getDoorType() == door_type) {
        auto sel = makeSelection(brush, BrushPickMode::Door);
        if (sel && sid != 0u) sel->previewItemId = sid;
        appendUniqueCandidate(out, std::move(sel), registry, client_data);
        return;
      }
    }
  }
}

} // namespace

std::vector<ItemBrushGroup> resolveItemBrushGroups(
    const Domain::Tile &tile, const Domain::Item &item, bool is_ground,
    const BrushRegistry *brushes, const BrushController *brush_controller,
    const Services::ClientDataService *client_data) {
  std::vector<ItemBrushGroup> groups;
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  if (!reg && !brush_controller) return groups;

  auto pushGroup = [&](const char *label, const char *icon, BrushPickMode mode,
                       std::vector<ItemBrushCandidate> cands) {
    if (!cands.empty()) {
      groups.push_back(ItemBrushGroup{label, icon, mode, std::move(cands)});
    }
  };

  if (reg) {
    std::vector<ItemBrushCandidate> ground_cands;
    collectGroundBrushesForSingleItem(tile, item, is_ground, *reg, client_data,
                                      ground_cands);
    pushGroup("Select Ground Brush", ICON_FA_LAYER_GROUP, BrushPickMode::Ground,
              std::move(ground_cands));

    constexpr std::array<
        std::tuple<const char *, const char *, BrushType, BrushPickMode>, 5>
        kTypedSpecs{{
            {"Select Wall Brush", ICON_FA_DUNGEON, BrushType::Wall,
             BrushPickMode::Wall},
            {"Select Wall Decoration", ICON_FA_PAINT_ROLLER,
             BrushType::WallDecoration, BrushPickMode::WallDecoration},
            {"Select Doodad Brush", ICON_FA_TREE, BrushType::Doodad,
             BrushPickMode::Doodad},
            {"Select Carpet Brush", ICON_FA_RUG, BrushType::Carpet,
             BrushPickMode::Carpet},
            {"Select Table Brush", ICON_FA_TABLE, BrushType::Table,
             BrushPickMode::Table},
        }};
    for (const auto &[label, icon, btype, mode] : kTypedSpecs) {
      std::vector<ItemBrushCandidate> cands;
      collectTypedItemBrushes(item, is_ground, btype, mode, *reg, client_data,
                              cands);
      pushGroup(label, icon, mode, std::move(cands));
    }

    std::vector<ItemBrushCandidate> border_cands;
    collectBorderBrushesForSingleItem(item, is_ground, *reg, client_data,
                                      border_cands);
    pushGroup("Select Border Brush", ICON_FA_BORDER_ALL, BrushPickMode::Border,
              std::move(border_cands));
  }

  std::vector<ItemBrushCandidate> door_cands;
  collectDoorBrushesForSingleItem(tile, item, is_ground, reg, brush_controller,
                                  client_data, door_cands);
  pushGroup("Select Door Brush", ICON_FA_DOOR_CLOSED, BrushPickMode::Door,
            std::move(door_cands));

  return groups;
}

std::optional<ResolvedBrushSelection> resolveCreatureBrushSelection(
    const Domain::Tile &tile, const Domain::Creature &creature,
    const BrushRegistry *brushes, const BrushController *brush_controller) {
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  if (reg && tile.getCreatureBrushId() != InvalidBrushId) {
    if (auto sel = selectBrushById(reg, tile.getCreatureBrushId(),
                                   BrushPickMode::Creature)) {
      return sel;
    }
  }
  if (brush_controller) {
    if (auto sel = brush_controller->resolveBrushFromTile(
            tile, BrushPickMode::Creature)) {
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
  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
resolveSpawnBrushSelection(const Domain::Tile &tile,
                           const BrushRegistry *brushes,
                           const BrushController *brush_controller) {
  const BrushRegistry *reg = resolveRegistry(brushes, brush_controller);
  if (reg && tile.getSpawnBrushId() != InvalidBrushId) {
    if (auto sel =
            selectBrushById(reg, tile.getSpawnBrushId(), BrushPickMode::Spawn)) {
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
    const BrushController *brush_controller, const BrushRegistry *registry,
    const Domain::Position &pos) {
  if (!tile) return std::nullopt;
  if (brush_controller) {
    if (const auto open = brush_controller->getDoorOpenStateAt(pos, &item);
        open.has_value()) {
      return open;
    }
  }
  const uint16_t sid = safeServerId(item);
  if (!registry || sid == 0u) return std::nullopt;
  const auto resolved = resolveDoorTarget(tile, registry, &item);
  if (!resolved.wallBrush || resolved.item != &item) return std::nullopt;
  if (const auto door = resolved.wallBrush->findDoorForItem(sid)) {
    return door->isOpen;
  }
  return std::nullopt;
}

} // namespace MapEditor::UI::BrowseFieldContextMenu
