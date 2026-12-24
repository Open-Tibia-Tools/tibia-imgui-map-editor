#include "GroundFloodFillTarget.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <unordered_set>

namespace MapEditor::Services::Map {

namespace {

constexpr size_t kMaxBorderAnchorSearchTiles = 512;
constexpr int32_t kMaxBorderAnchorSearchRadius = 64;

bool containsU32(const std::vector<uint32_t> &vec, uint32_t value) noexcept {
  return value != 0 && std::find(vec.begin(), vec.end(), value) != vec.end();
}

bool groundBrushMatchesVisualOrName(const Brushes::GroundBrush *gb,
                                    uint32_t clientId, uint32_t firstSpriteId,
                                    std::string_view name,
                                    const ClientDataService *clientData,
                                    bool checkVisual, bool checkName,
                                    bool allowSpriteFallback = true) {
  if (!gb || !clientData) return false;
  bool hasDrawable = false;
  auto pass = [&](bool allowZero) {
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (!allowZero && chance == 0) continue;
      if (chance > 0) hasDrawable = true;
      const auto *def = clientData->getItemTypeByServerId(id);
      if (!def) continue;
      if (checkVisual &&
          ((clientId != 0 && def->client_id == clientId) ||
           (allowSpriteFallback && firstSpriteId != 0 &&
            def->getFirstSpriteId() == firstSpriteId))) return true;
      if (checkName && !name.empty() && namesEqualCI(def->name, name)) return true;
    }
    return false;
  };
  return pass(false) || (!hasDrawable && pass(true));
}

bool isOwnedByOtherGroundBrush(const Brushes::BrushRegistry &registry,
                               uint16_t sid,
                               const Brushes::GroundBrush *targetGb) {
  for (Brushes::IBrush *b : registry.getRegisteredBrushesForItem(sid)) {
    if (!b || b == targetGb || b->getType() != Brushes::BrushType::Ground) continue;
    const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(b);
    if (!gb) continue;
    if (gb->isBorderItem(sid)) return true;
    for (const auto &[gid, chance] : gb->getGroundItems()) {
      if (gid == sid && chance > 0) return true;
    }
  }
  return false;
}

bool groundBrushHasGroundItemId(const Brushes::GroundBrush &gb,
                                uint16_t itemId) {
  for (const auto &[id, _] : gb.getGroundItems()) {
    if (id == itemId) return true;
  }
  return false;
}

const Brushes::GroundBrush *findMatchingGroundBrushVisualOrName(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    const Domain::ItemType &def, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData,
    const Brushes::GroundBrush *excludeBrush, bool allowScanAll = true) {
  if (!clientData) return nullptr;
  const uint32_t clientId = def.client_id;
  const uint32_t firstSpriteId = def.getFirstSpriteId();
  const std::string_view itemName = def.name;
  const bool hasVisual = clientId != 0 || firstSpriteId != 0;
  const bool hasName = def.isGround() && !itemName.empty();
  if (!hasVisual && !hasName) return nullptr;
  auto matches = [&](const Brushes::GroundBrush *gb, bool vis, bool nm) {
    return gb && gb != excludeBrush &&
           groundBrushMatchesVisualOrName(gb, clientId, firstSpriteId, itemName,
                                          clientData, vis, nm);
  };
  auto scanNeighbors = [&](bool vis, bool nm) -> const Brushes::GroundBrush * {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const Domain::Tile *nb = map.getTile(pos.x + dx, pos.y + dy, pos.z);
        if (!nb) continue;
        if (const auto *gb = Brushes::GroundBrush::resolveGroundBrush(registry, *nb);
            matches(gb, vis, nm)) return gb;
      }
    }
    return nullptr;
  };
  auto scanAll = [&](bool vis, bool nm) -> const Brushes::GroundBrush * {
    for (Brushes::IBrush *brush : registry.getAllBrushes()) {
      if (!brush || brush->getType() != Brushes::BrushType::Ground) continue;
      if (const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(brush);
          matches(gb, vis, nm)) return gb;
    }
    return nullptr;
  };
  if (hasVisual) {
    if (const auto *gb = scanNeighbors(true, false)) return gb;
    if (allowScanAll) {
      if (const auto *gb = scanAll(true, false)) return gb;
    }
  }
  if (hasName) {
    if (const auto *gb = scanNeighbors(false, true)) return gb;
    if (allowScanAll) {
      if (const auto *gb = scanAll(false, true)) return gb;
    }
  }
  return nullptr;
}

const Brushes::GroundBrush *resolveGroundBrushForTile(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Tile &tile,
    bool allowScanAll);

const Brushes::GroundBrush *resolveBorderItemToGroundBrush(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Position &tilePos,
    const Domain::Item &borderItem, const Brushes::GroundBrush &activeBrush) {
  if (!isGroundBorderCandidate(&borderItem, registry, clientData)) return nullptr;
  const uint16_t sid = static_cast<uint16_t>(borderItem.getServerId());
  const Domain::ItemType *def = lookupFillItemType(&borderItem, clientData);

  // 1. Prefer an 8-neighbor ground brush that owns this border item
  //    (cardinal + name match > cardinal > diagonal + name match > diagonal).
  const Brushes::GroundBrush *cardinalAny = nullptr;
  const Brushes::GroundBrush *diagName = nullptr;
  const Brushes::GroundBrush *diagAny = nullptr;
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) continue;
      const Domain::Tile *nb = map.getTile(tilePos.x + dx, tilePos.y + dy, tilePos.z);
      if (!nb) continue;
      const auto *gb = resolveGroundBrushForTile(map, registry, clientData, *nb, false);
      if (!gb || gb == &activeBrush || !gb->isBorderItem(sid)) continue;
      const bool cardinal = (dx == 0 || dy == 0);
      const bool nameMatch = def && !def->name.empty() && namesEqualCI(gb->getName(), def->name);
      if (cardinal && nameMatch) return gb;
      if (cardinal && !cardinalAny) cardinalAny = gb;
      else if (!cardinal && nameMatch && !diagName) diagName = gb;
      else if (!cardinal && !diagAny) diagAny = gb;
    }
  }
  if (cardinalAny) return cardinalAny;
  if (diagName) return diagName;
  if (diagAny) return diagAny;
  // 2. Check the seed tile itself.
  if (const Domain::Tile *tile = map.getTile(tilePos)) {
    if (const auto *gb = resolveGroundBrushForTile(map, registry, clientData, *tile, false);
        gb && gb != &activeBrush && gb->isBorderItem(sid)) return gb;
  }
  // Do not hijack activeBrush's own shared-template border via another brush
  // when neither neighbors nor the seed tile own the border.
  if (activeBrush.isBorderItem(sid)) return nullptr;
  // 3. Registry owners: prefer name match (e.g. "grass" over "grass pitfall").
  const Brushes::GroundBrush *firstCandidate = nullptr;
  for (Brushes::IBrush *b : registry.getRegisteredBrushesForItem(sid)) {
    if (!b || b == &activeBrush || b->getType() != Brushes::BrushType::Ground) continue;
    const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(b);
    if (!gb || !gb->isBorderItem(sid)) continue;
    if (def && !def->name.empty() && namesEqualCI(gb->getName(), def->name)) return gb;
    if (!firstCandidate) firstCandidate = gb;
  }
  return firstCandidate;
}

std::optional<Domain::Position> findReachableGroundAnchorForBorder(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Position &startPos,
    const Brushes::GroundBrush &borderBrush, bool constrainToRoom,
    int32_t maxRadius) {
  const GroundPatchMatcher matcher(registry, clientData, &borderBrush, 0, false);
  const int32_t radius = std::clamp<int32_t>(maxRadius, 1, kMaxBorderAnchorSearchRadius);
  auto inRadius = [&](int32_t x, int32_t y) noexcept {
    return std::abs(static_cast<int64_t>(x) - startPos.x) <= radius &&
           std::abs(static_cast<int64_t>(y) - startPos.y) <= radius;
  };
  auto isBlocked = [&](const Domain::Tile *t) {
    return constrainToRoom && t && Fill::isWallOrDoorTile(*t, &registry, clientData);
  };
  if (const Domain::Tile *st = map.getTile(startPos);
      st && !isBlocked(st) && matcher.matchesGround(st)) {
    return startPos;
  }

  std::unordered_set<Domain::Position, Fill::FillPosHash> visited;
  std::queue<Domain::Position> queue;
  visited.insert(startPos);
  queue.push(startPos);
  size_t popped = 0;
  while (!queue.empty() && popped < kMaxBorderAnchorSearchTiles) {
    const Domain::Position pos = queue.front();
    queue.pop();
    ++popped;
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (nx64 < std::numeric_limits<int32_t>::min() || nx64 > std::numeric_limits<int32_t>::max() ||
            ny64 < std::numeric_limits<int32_t>::min() || ny64 > std::numeric_limits<int32_t>::max()) continue;
        const Domain::Position next{static_cast<int32_t>(nx64), static_cast<int32_t>(ny64), startPos.z};
        if (!Fill::withinMapBounds(map, next.x, next.y, next.z)) continue;
        if (!inRadius(next.x, next.y)) continue;
        if (constrainToRoom && dx != 0 && dy != 0) {
          const Domain::Tile *o1 = map.getTile(next.x, pos.y, startPos.z);
          const Domain::Tile *o2 = map.getTile(pos.x, next.y, startPos.z);
          if ((o1 && Fill::isWallOrDoorTile(*o1, &registry, clientData)) ||
              (o2 && Fill::isWallOrDoorTile(*o2, &registry, clientData))) continue;
        }
        const Domain::Tile *nt = map.getTile(next);
        if (!nt || isBlocked(nt)) continue;
        if (matcher.matchesGround(nt)) return next;
        if (visited.size() < kMaxBorderAnchorSearchTiles &&
            matcher.tileHasTargetBorder(*nt) && visited.insert(next).second) {
          queue.push(next);
        }
      }
    }
  }
  return std::nullopt;
}

} // namespace

bool namesEqualCI(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char la = static_cast<unsigned char>(a[i]);
    unsigned char lb = static_cast<unsigned char>(b[i]);
    if (la >= 'A' && la <= 'Z') la = static_cast<unsigned char>(la + ('a' - 'A'));
    if (lb >= 'A' && lb <= 'Z') lb = static_cast<unsigned char>(lb + ('a' - 'A'));
    if (la != lb) return false;
  }
  return true;
}

const Domain::ItemType *
lookupFillItemType(const Domain::Item *item,
                   const ClientDataService *clientData) noexcept {
  if (!item) return nullptr;
  if (const auto *cached = item->getType()) return cached;
  return clientData ? clientData->getItemTypeByServerId(item->getServerId()) : nullptr;
}

bool isGroundBorderCandidate(const Domain::Item *item,
                             const Brushes::BrushRegistry &registry,
                             const ClientDataService * /*clientData*/) {
  return item != nullptr &&
         registry.isRegisteredBorderItem(
             static_cast<uint16_t>(item->getServerId()));
}

const Brushes::GroundBrush *resolveGroundBrushForGroundItem(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Tile &tile) {
  return resolveGroundBrushForTile(map, registry, clientData, tile, true);
}

namespace {

const Brushes::GroundBrush *resolveGroundBrushForTile(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Tile &tile,
    bool allowScanAll) {
  if (const auto *resolved = Brushes::GroundBrush::resolveGroundBrush(registry, tile)) {
    return resolved;
  }
  const Domain::Item *ground = tile.getGround();
  if (!ground) return nullptr;
  const uint16_t groundId = static_cast<uint16_t>(ground->getServerId());

  // Pass 1: Direct ground items including chance="0" variants (e.g. 470, 8315..8322).
  for (Brushes::IBrush *b : registry.getRegisteredBrushesForItem(groundId)) {
    if (const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(b);
        gb && groundBrushHasGroundItemId(*gb, groundId)) return gb;
  }

  // Pass 2: Border items placed directly in tile->ground without ground_equivalent.
  const Domain::ItemType *def = lookupFillItemType(ground, clientData);
  const Domain::Position &pos = tile.getPosition();
  const Brushes::GroundBrush *nameMatch = nullptr;
  const Brushes::GroundBrush *firstBorderMatch = nullptr;
  for (Brushes::IBrush *b : registry.getRegisteredBrushesForItem(groundId)) {
    const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(b);
    if (!gb || !gb->isBorderItem(groundId)) continue;
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const Domain::Tile *nb = map.getTile(pos.x + dx, pos.y + dy, pos.z);
        if (nb && Brushes::GroundBrush::resolveGroundBrush(registry, *nb) == gb) return gb;
      }
    }
    if (!nameMatch && def && !def->name.empty() && namesEqualCI(gb->getName(), def->name)) {
      nameMatch = gb;
    }
    if (!firstBorderMatch) firstBorderMatch = gb;
  }
  if (nameMatch) return nameMatch;
  if (firstBorderMatch) return firstBorderMatch;

  // Pass 3: Visual/name fallback matching MagicWandTargetResolver.
  return def ? findMatchingGroundBrushVisualOrName(
                   map, pos, *def, registry, clientData, nullptr, allowScanAll)
             : nullptr;
}

} // namespace

GroundPatchMatcher::GroundPatchMatcher(
    const Brushes::BrushRegistry &registry, const ClientDataService *clientData,
    const Brushes::GroundBrush *targetBrush, uint16_t rawGroundId,
    bool matchEmpty)
    : registry_(registry), clientData_(clientData), targetBrush_(targetBrush),
      rawGroundId_(rawGroundId), matchEmpty_(matchEmpty) {
  if (!targetBrush_ || !clientData_) return;
  bool hasDrawable = false;
  for (const auto &[_, chance] : targetBrush_->getGroundItems()) {
    if (chance > 0) { hasDrawable = true; break; }
  }
  for (const auto &[id, chance] : targetBrush_->getGroundItems()) {
    if (hasDrawable && chance == 0) continue;
    const auto *def = clientData_->getItemTypeByServerId(id);
    if (!def) continue;
    if (def->client_id != 0 && !containsU32(clientIds_, def->client_id)) clientIds_.push_back(def->client_id);
    if (const uint32_t spriteId = def->getFirstSpriteId();
        spriteId != 0 && !containsU32(spriteIds_, spriteId)) spriteIds_.push_back(spriteId);
    if (!def->name.empty() && !matchesLowerName(def->name)) lowerNames_.push_back(def->name);
  }
}

bool GroundPatchMatcher::matchesLowerName(std::string_view name) const noexcept {
  if (name.empty()) return false;
  for (const auto &candidate : lowerNames_) {
    if (namesEqualCI(candidate, name)) return true;
  }
  return false;
}

bool GroundPatchMatcher::matchesVisual(const Domain::ItemType &def,
                                       bool allowSpriteFallback) const noexcept {
  return containsU32(clientIds_, def.client_id) ||
         (allowSpriteFallback && containsU32(spriteIds_, def.getFirstSpriteId()));
}

bool GroundPatchMatcher::matchesGround(const Domain::Tile *tile) const {
  if (matchEmpty_) return !tile || !tile->hasGround();
  if (!tile || !tile->hasGround()) return false;
  const Domain::Item *ground = tile->getGround();
  if (!ground) return false;
  if (targetBrush_ != nullptr) {
    const auto *tileGb = Brushes::GroundBrush::resolveGroundBrush(registry_, *tile);
    if (tileGb == targetBrush_ || targetBrush_->ownsItem(ground)) return true;
    const auto *def = lookupFillItemType(ground, clientData_);
    if (!def) return false;
    return !tileGb ? (matchesLowerName(def->name) || matchesVisual(*def, true))
                   : matchesVisual(*def, false);
  }
  return Brushes::GroundBrush::resolveGroundBrush(registry_, *tile) == nullptr &&
         static_cast<uint16_t>(ground->getServerId()) == rawGroundId_;
}

bool GroundPatchMatcher::itemBelongsToTargetBorder(const Domain::Item &item) const {
  if (!targetBrush_) return false;
  const uint16_t sid = static_cast<uint16_t>(item.getServerId());
  if (targetBrush_->isBorderItem(sid)) return true;
  if (!isGroundBorderCandidate(&item, registry_, clientData_) ||
      isOwnedByOtherGroundBrush(registry_, sid, targetBrush_)) return false;
  const auto *def = lookupFillItemType(&item, clientData_);
  return def && matchesLowerName(def->name);
}

bool GroundPatchMatcher::tileHasTargetBorder(const Domain::Tile &tile) const {
  if (!targetBrush_) return false;
  for (const auto &item : tile.getItems()) {
    if (item && itemBelongsToTargetBorder(*item)) return true;
  }
  return false;
}

GroundFillSeed resolveGroundFillSeed(const Domain::ChunkedMap &map,
                                     const Brushes::BrushRegistry &registry,
                                     const ClientDataService *clientData,
                                     const Domain::Position &startPos,
                                     const Brushes::GroundBrush &activeBrush,
                                     const GroundFloodFillOptions *options) {
  GroundFillSeed out;
  const bool constrainToRoom = options ? options->constrain_to_room : false;
  const int32_t maxRadius =
      options ? std::clamp<int32_t>(options->max_radius, 1,
                                      Fill::kDefaultMaxFloodRadius)
              : Fill::kDefaultMaxFloodRadius;
  const uint16_t hoveredItemId = options ? options->hovered_item_id : uint16_t{0};

  const Domain::Tile *startTile = map.getTile(startPos);
  if (constrainToRoom && startTile &&
      Fill::isWallOrDoorTile(*startTile, &registry, clientData)) return out;

  auto tryBorderItem = [&](const Domain::Item &item) -> bool {
    const auto *borderBrush = resolveBorderItemToGroundBrush(
        map, registry, clientData, startPos, item, activeBrush);
    if (!borderBrush || borderBrush == &activeBrush) return false;
    if (const auto anchor = findReachableGroundAnchorForBorder(
            map, registry, clientData, startPos, *borderBrush, constrainToRoom, maxRadius)) {
      out.kind = GroundFillSeed::Kind::GroundPatch;
      out.seedPos = *anchor;
      out.sourceBrush = borderBrush;
      return true;
    }
    out.kind = GroundFillSeed::Kind::BorderOnly;
    out.seedPos = startPos;
    out.sourceBrush = borderBrush;
    return true;
  };

  // Priority 1: Explicit Pixel-Perfect hovered border item on the start tile.
  if (hoveredItemId != 0 && startTile) {
    const auto &items = startTile->getItems();
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
      if (*it && static_cast<uint16_t>((*it)->getServerId()) == hoveredItemId &&
          isGroundBorderCandidate(it->get(), registry, clientData)) {
        if (tryBorderItem(**it)) return out;
        break;
      }
    }
  }
  // Priority 2: Ground item on the start tile.
  if (startTile && startTile->hasGround()) {
    const auto *gb = resolveGroundBrushForGroundItem(map, registry, clientData, *startTile);
    if (gb && gb != &activeBrush) {
      out.kind = GroundFillSeed::Kind::GroundPatch;
      out.seedPos = startPos;
      out.sourceBrush = gb;
      return out;
    }
    if (!gb) {
      const uint16_t rawId = static_cast<uint16_t>(startTile->getGround()->getServerId());
      if (rawId != 0 && !activeBrush.ownsItem(startTile->getGround())) {
        out.kind = GroundFillSeed::Kind::GroundPatch;
        out.seedPos = startPos;
        out.rawGroundId = rawId;
        return out;
      }
    }
  }
  // Priority 3: Stacked border fallback (empty ground OR same underlying ground).
  if (startTile) {
    const auto &items = startTile->getItems();
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
      if (*it && isGroundBorderCandidate(it->get(), registry, clientData) &&
          tryBorderItem(**it)) return out;
    }
    if (startTile->hasGround()) return out;
  }
  // Priority 4: Pure empty void.
  out.kind = GroundFillSeed::Kind::GroundPatch;
  out.seedPos = startPos;
  out.matchEmpty = true;
  return out;
}

} // namespace MapEditor::Services::Map
