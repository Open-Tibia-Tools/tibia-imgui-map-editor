#include "MagicWandTargetResolver.h"
#include "Rendering/Selection/MagicWandVisualMatcher.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/GroundBrushVisualMatcher.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>

namespace MapEditor::Rendering {

using namespace Domain::Selection;

namespace {

bool nameMatchesTarget(const MagicWandTarget &target, std::string_view name) noexcept {
  if (name.empty()) return false;
  return (!target.primary_name.empty() &&
          Utils::equalsIgnoreCaseAscii(name, target.primary_name)) ||
         (!target.item_name.empty() &&
          Utils::equalsIgnoreCaseAscii(name, target.item_name));
}

bool isBorderCandidate(const Domain::Item *item, const Brushes::BrushRegistry *registry,
                       const Services::ClientDataService *client_data) {
  if (!item) return false;
  if (const auto *def = Services::Map::lookupItemType(item, client_data);
      def && def->isBorder()) return true;
  return registry && registry->getBorderItemMetadata(item->getServerId()) != nullptr;
}

template <typename BrushT>
const BrushT *findBrushForItem(const Brushes::BrushRegistry *registry, uint16_t item_id, Brushes::BrushType type) {
  if (!registry) return nullptr;
  for (const Brushes::IBrush *brush : registry->getRegisteredBrushesForItem(item_id)) {
    if (brush && brush->getType() == type) { if (const auto *typed = Brushes::asBrush<BrushT>(brush)) return typed; }
  }
  return nullptr;
}

std::vector<const Brushes::WallBrush *> collectConnectedWallBrushes(
    const Brushes::BrushRegistry *registry, const Brushes::WallBrush *seed) {
  if (!seed) return {};
  std::vector<const Brushes::WallBrush *> family{seed};
  if (!registry || seed->getType() != Brushes::BrushType::Wall) return family;

  std::vector<const Brushes::WallBrush *> all_walls;
  for (const Brushes::IBrush *brush : registry->getAllBrushes()) {
    if (brush && brush->getType() == Brushes::BrushType::Wall) {
      if (const auto *wb = Brushes::asBrush<Brushes::WallBrush>(brush)) all_walls.push_back(wb);
    }
  }
  for (size_t i = 0; i < family.size(); ++i) {
    for (const auto *cand : all_walls) {
      if (family[i]->connectsTo(cand) &&
          std::find(family.begin(), family.end(), cand) == family.end()) {
        family.push_back(cand);
      }
    }
  }
  return family;
}

void collectWallBrushItems(const Domain::Tile &tile, const MagicWandTarget &target,
                           const Services::ClientDataService *client_data,
                           const MagicWandVisualMatcher *vm,
                           std::vector<SelectionEntry> &out) {
  const Domain::Position &pos = tile.getPosition();
  const auto &items = tile.getItems();
  const bool vis = vm && vm->isActive();
  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (!item) continue;
    bool owned = false;
    if (!target.wall_family.empty()) {
      for (const auto *wb : target.wall_family) {
        if (wb && wb->ownsItem(item)) { owned = true; break; }
      }
    } else if (target.wall_brush && target.wall_brush->ownsItem(item)) {
      owned = true;
    }
    if (owned || nameMatchesTarget(target, MagicWandTargetResolver::getItemName(item, client_data)) ||
        (vis && vm->matchesItem(item, false))) {
      out.push_back(SelectionEntry::forItem(pos, idx, item->getServerId()));
    }
  }
}

template <typename BrushT>
void collectBrushItems(const Domain::Tile &tile, const BrushT *brush,
                       const MagicWandTarget &target,
                       const Services::ClientDataService *client_data,
                       const MagicWandVisualMatcher *vm,
                       std::vector<SelectionEntry> &out) {
  const Domain::Position &pos = tile.getPosition();
  const auto &items = tile.getItems();
  const bool vis = vm && vm->isActive();
  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (item && ((brush && brush->ownsItem(item)) ||
                 nameMatchesTarget(target, MagicWandTargetResolver::getItemName(item, client_data)) ||
                 (vis && vm->matchesItem(item, false)))) {
      out.push_back(SelectionEntry::forItem(pos, idx, item->getServerId()));
    }
  }
}

bool visualMatchesDef(const Domain::ItemType *def, uint32_t client_id,
                      uint32_t first_sprite_id) noexcept {
  return def && ((client_id != 0 && def->client_id == client_id) ||
                 (first_sprite_id != 0 && def->getFirstSpriteId() == first_sprite_id));
}

MagicWandTarget resolveItemTarget(
    const Domain::ChunkedMap &map, const Domain::Tile &tile,
    const Domain::Item *item, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data, bool show_creatures,
    bool show_spawns) {
  MagicWandTarget target;
  if (!item) return target;
  const auto *def = Services::Map::lookupItemType(item, client_data);
  target.origin = tile.getPosition();
  target.item_id = item->getServerId();
  target.client_id = def ? def->client_id : 0;
  target.first_sprite_id = def ? def->getFirstSpriteId() : 0;
  target.clicked_ground_slot = (item == tile.getGround());
  target.item_name = std::string(MagicWandTargetResolver::getItemName(item, client_data));
  target.match_by_name = !target.item_name.empty();
  target.show_creatures = show_creatures;
  target.show_spawns = show_spawns;

  auto adoptName = [&](const Brushes::IBrush *brush) {
    target.primary_name = (brush && !brush->getName().empty()) ? brush->getName() : target.item_name;
  };

  if (registry) {
    if (!target.clicked_ground_slot && isBorderCandidate(item, registry, client_data)) {
      if (const auto *gb = Brushes::GroundBrush::resolveGroundBrush(*registry, tile);
          gb && gb->isBorderItem(target.item_id)) {
        target.kind = MagicWandTargetKind::GroundBrush; target.ground_brush = gb; adoptName(gb);
        target.item_name.clear(); return target;
      }
      const Domain::Position &pos = tile.getPosition();
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) continue;
          const Domain::Position nb_pos{pos.x + dx, pos.y + dy, pos.z};
          const Domain::Tile *nb = map.getTile(nb_pos);
          if (!nb) continue;
          if (const auto *gb = Brushes::GroundBrush::resolveGroundBrush(*registry, *nb);
              gb && gb->isBorderItem(target.item_id)) {
            target.kind = MagicWandTargetKind::GroundBrush; target.ground_brush = gb;
            target.origin = nb_pos; adoptName(gb); target.item_name.clear(); return target;
          }
        }
      }
    }
    if (target.clicked_ground_slot) {
      if (const auto *gb = Brushes::GroundBrush::resolveGroundBrush(*registry, tile)) {
        target.kind = MagicWandTargetKind::GroundBrush; target.ground_brush = gb; adoptName(gb); return target;
      }
    }
    if (const auto *gb = findBrushForItem<Brushes::GroundBrush>(
            registry, target.item_id, Brushes::BrushType::Ground)) {
      target.kind = MagicWandTargetKind::GroundBrush; target.ground_brush = gb; adoptName(gb); return target;
    }
    if (target.clicked_ground_slot || (def && def->isGround())) {
      const auto match = Services::Map::findMatchingGroundBrushByVisualOrName(
          map, tile.getPosition(), registry, client_data,
          {.clientId = target.client_id,
           .firstSpriteId = target.first_sprite_id,
           .itemName = target.item_name,
           .allowNameMatch = !target.item_name.empty(),
           .allowScanAll = true});
      if (match.brush) {
        target.kind = MagicWandTargetKind::GroundBrush;
        target.ground_brush = match.brush;
        adoptName(match.brush);
        if (match.matchedVisualOnly) target.item_name.clear();
        return target;
      }
    }
    if (const auto *wb = findBrushForItem<Brushes::WallBrush>(registry, target.item_id, Brushes::BrushType::Wall)) {
      target.kind = MagicWandTargetKind::WallBrush; target.wall_brush = wb; target.wall_family = collectConnectedWallBrushes(registry, wb); adoptName(wb); target.item_name.clear(); return target;
    }
    if (const auto *wd = findBrushForItem<Brushes::WallBrush>(registry, target.item_id, Brushes::BrushType::WallDecoration)) {
      target.kind = MagicWandTargetKind::WallBrush; target.wall_brush = wd; target.wall_family.push_back(wd); adoptName(wd); target.item_name.clear(); return target;
    }
    if (const auto *cb = findBrushForItem<Brushes::CarpetBrush>(registry, target.item_id, Brushes::BrushType::Carpet)) {
      target.kind = MagicWandTargetKind::CarpetBrush; target.carpet_brush = cb; adoptName(cb); target.item_name.clear(); return target;
    }
    if (const auto *tb = findBrushForItem<Brushes::TableBrush>(registry, target.item_id, Brushes::BrushType::Table)) {
      target.kind = MagicWandTargetKind::TableBrush; target.table_brush = tb; adoptName(tb); target.item_name.clear(); return target;
    }
    if (const auto *db = findBrushForItem<Brushes::DoodadBrush>(registry, target.item_id, Brushes::BrushType::Doodad)) {
      target.kind = MagicWandTargetKind::DoodadBrush; target.doodad_brush = db; adoptName(db); target.item_name.clear(); return target;
    }
  }

  target.kind = MagicWandTargetKind::ItemFamily;
  target.primary_name = target.item_name;
  return target;
}

} // namespace

std::string MagicWandTarget::displayLabel() const {
  if (!primary_name.empty()) return primary_name;
  if (!item_name.empty()) return item_name;
  if (!creature_name.empty()) return creature_name;
  if (item_id != 0) return "Item #" + std::to_string(item_id);
  return "Target";
}

std::string_view MagicWandTargetResolver::getItemName(
    const Domain::Item *item,
    const Services::ClientDataService *client_data) noexcept {
  const auto *def = Services::Map::lookupItemType(item, client_data);
  return def ? std::string_view(def->name) : std::string_view{};
}

bool MagicWandTargetResolver::tileHasWallOrDoor(
    const Domain::Tile &tile, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data) {
  for (const auto &item_ptr : tile.getItems()) {
    const Domain::Item *item = item_ptr.get();
    if (!item) continue;
    if (const auto *def = Services::Map::lookupItemType(item, client_data);
        def && (def->isWall() || def->isDoor())) {
      return true;
    }
    if (!registry) continue;
    for (const Brushes::IBrush *brush : registry->getRegisteredBrushesForItem(item->getServerId())) {
      if (brush && (brush->getType() == Brushes::BrushType::Wall ||
                    brush->getType() == Brushes::BrushType::Door)) {
        return true;
      }
    }
  }
  return false;
}

MagicWandTarget MagicWandTargetResolver::resolve(
    const Domain::ChunkedMap &map, const SelectionEntry &hit,
    const Domain::Position &fallback_pos,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data, bool show_creatures,
    bool show_spawns) {
  const Domain::Position seed_pos =
      hit.isValid() ? hit.getPosition() : fallback_pos;
  const Domain::Tile *tile = map.getTile(seed_pos);
  if (!tile) return {};

  if (hit.isValid()) {
    if (hit.getType() == EntityType::Creature && show_creatures && tile->hasCreature()) {
      MagicWandTarget target;
      target.kind = MagicWandTargetKind::Creature; target.origin = seed_pos;
      target.creature_name = tile->getCreature()->name; target.primary_name = target.creature_name;
      target.show_creatures = show_creatures; target.show_spawns = show_spawns;
      return target;
    }
    if (hit.getType() == EntityType::Ground && tile->getGround())
      return resolveItemTarget(map, *tile, tile->getGround(), registry, client_data, show_creatures, show_spawns);
    if (hit.getType() == EntityType::Item) {
      if (const auto *item = tile->getItem(hit.getStackIndex()))
        return resolveItemTarget(map, *tile, item, registry, client_data, show_creatures, show_spawns);
    }
  }
  // Fallback for empty hit or Spawn marker: render-layer order (OnTop > Common > OnBottom), then ground.
  const auto &items = tile->getItems();
  int best_layer = -1;
  const Domain::Item *best_item = nullptr;
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) continue;
    const auto *def = Services::Map::lookupItemType(it->get(), client_data);
    const int layer = (def && def->isOnTop()) ? 2 : ((def && def->isOnBottom()) ? 0 : 1);
    if (layer > best_layer) { best_layer = layer; best_item = it->get(); if (layer == 2) break; }
  }
  if (best_item) return resolveItemTarget(map, *tile, best_item, registry, client_data, show_creatures, show_spawns);
  if (tile->getGround()) return resolveItemTarget(map, *tile, tile->getGround(), registry, client_data, show_creatures, show_spawns);
  return {};
}

bool MagicWandTargetResolver::groundBelongsToPatch(
    const Domain::Tile &tile, const MagicWandTarget &target,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data,
    const MagicWandVisualMatcher *visual_matcher) {
  if (target.kind != MagicWandTargetKind::GroundBrush || !target.ground_brush) return false;
  const auto *tile_gb = registry ? Brushes::GroundBrush::resolveGroundBrush(*registry, tile) : nullptr;
  if (tile_gb == target.ground_brush) return true;
  const Domain::Item *ground = tile.getGround();
  if (!ground) return false;
  if (target.ground_brush->ownsItem(ground)) return true;
  const auto *def = Services::Map::lookupItemType(ground, client_data);
  if (!tile_gb) {
    if (nameMatchesTarget(target, def ? std::string_view(def->name) : std::string_view{})) return true;
    if (def && Services::Map::groundBrushMatchesVisualOrName(
                   target.ground_brush, def->client_id, def->getFirstSpriteId(),
                   def->name, client_data,
                   {.checkVisual = true,
                    .checkName = true,
                    .allowSpriteFallback = true})) return true;
  } else if (def && Services::Map::groundBrushMatchesVisualOrName(
                        target.ground_brush, def->client_id, 0u, {},
                        client_data,
                        {.checkVisual = true,
                         .checkName = false,
                         .allowSpriteFallback = false})) {
    return true;
  }
  return visual_matcher && visual_matcher->isActive() && visual_matcher->matchesItem(ground, true);
}

bool MagicWandTargetResolver::collectGroundBorderMatches(
    const Domain::Tile &tile, const MagicWandTarget &target,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data,
    std::vector<SelectionEntry> &out,
    const MagicWandVisualMatcher *visual_matcher) {
  if (target.kind != MagicWandTargetKind::GroundBrush || !target.ground_brush) return false;
  const Domain::Position &pos = tile.getPosition();
  const size_t before = out.size();
  const auto &items = tile.getItems();
  const bool vis_wall = visual_matcher && visual_matcher->isWallStructureSeed();
  const bool vis_ground = visual_matcher && visual_matcher->isGroundSeed();
  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (!item) continue;
    const uint16_t sid = item->getServerId();
    const bool direct_match = target.ground_brush->isBorderItem(sid);
    const bool name_match =
        !direct_match && isBorderCandidate(item, registry, client_data) &&
        nameMatchesTarget(target, getItemName(item, client_data)) &&
        !Services::Map::isOwnedByOtherGroundBrush(registry, sid, target.ground_brush);
    if (direct_match || name_match ||
        (vis_wall && visual_matcher->matchesItem(item, false)) ||
        (vis_ground && visual_matcher->matchesGroundBorderItem(item))) {
      out.push_back(SelectionEntry::forItem(pos, idx, sid));
    }
  }
  return out.size() > before;
}

bool MagicWandTargetResolver::collectTileMatches(
    const Domain::Tile &tile, const MagicWandTarget &target,
    bool select_ground_slot, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data,
    std::vector<SelectionEntry> &out,
    const MagicWandVisualMatcher *visual_matcher) {
  const Domain::Position &pos = tile.getPosition();
  const size_t before = out.size();
  const auto &items = tile.getItems();
  const Domain::Item *ground = tile.getGround();
  const bool vis = visual_matcher && visual_matcher->isActive();

  switch (target.kind) {
  case MagicWandTargetKind::GroundBrush:
    if (select_ground_slot && ground && groundBelongsToPatch(tile, target, registry, client_data, visual_matcher)) {
      out.push_back(SelectionEntry::forGround(pos, ground->getServerId()));
    }
    (void)collectGroundBorderMatches(tile, target, registry, client_data, out, visual_matcher);
    break;
  case MagicWandTargetKind::WallBrush:
    collectWallBrushItems(tile, target, client_data, visual_matcher, out);
    break;
  case MagicWandTargetKind::CarpetBrush:
    collectBrushItems(tile, target.carpet_brush, target, client_data, visual_matcher, out);
    break;
  case MagicWandTargetKind::TableBrush:
    collectBrushItems(tile, target.table_brush, target, client_data, visual_matcher, out);
    break;
  case MagicWandTargetKind::DoodadBrush:
    if (select_ground_slot && ground &&
        ((target.doodad_brush && target.doodad_brush->ownsItem(ground)) ||
         nameMatchesTarget(target, getItemName(ground, client_data)) ||
         (vis && visual_matcher->matchesItem(ground, true)))) {
      out.push_back(SelectionEntry::forGround(pos, ground->getServerId()));
    }
    collectBrushItems(tile, target.doodad_brush, target, client_data, visual_matcher, out);
    break;
  case MagicWandTargetKind::ItemFamily: {
    auto matchesFamily = [&](const Domain::Item *item, bool is_ground) -> bool {
      if (!item) return false;
      if (item->getServerId() == target.item_id) return true;
      const auto *def = Services::Map::lookupItemType(item, client_data);
      if (def && (visualMatchesDef(def, target.client_id, target.first_sprite_id) ||
                  (target.match_by_name &&
                   Utils::equalsIgnoreCaseAscii(def->name, target.item_name)))) return true;
      return vis && visual_matcher->matchesItem(item, is_ground);
    };
    if (select_ground_slot && ground && matchesFamily(ground, true)) {
      out.push_back(SelectionEntry::forGround(pos, ground->getServerId()));
    }
    for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
      if (matchesFamily(items[idx].get(), false)) out.push_back(SelectionEntry::forItem(pos, idx, items[idx]->getServerId()));
    }
    break;
  }
  case MagicWandTargetKind::Creature:
    if (target.show_creatures && tile.hasCreature() && tile.getCreature()->name == target.creature_name)
      out.push_back(SelectionEntry::forCreature(pos));
    break;
  case MagicWandTargetKind::None: break;
  }
  return out.size() > before;
}

} // namespace MapEditor::Rendering
