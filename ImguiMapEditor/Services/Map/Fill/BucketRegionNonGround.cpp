#include "Services/Map/Fill/BucketRegionInternal.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/RoomOverlayFillStrategy.h"
#include "Services/Map/Fill/ScatterEraseFillStrategies.h"
#include "Services/Map/Fill/SurfaceFillStrategies.h"
#include <algorithm>
#include <format>
#include <queue>

namespace MapEditor::Services::Map::Fill::BucketInternal {

namespace {

void pushWallEntities(const Domain::Tile &tile, const Domain::Position &pos,
                      const Brushes::BrushRegistry &reg,
                      const Brushes::WallBrush *onlyBrush,
                      std::vector<EntityId> &out) {
  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (!items[i]) {
      continue;
    }
    const auto *wb = resolveBaseWallBrush(*items[i], reg);
    if (wb &&
        (!onlyBrush || wb == onlyBrush || onlyBrush->ownsItem(items[i].get()))) {
      out.emplace_back(pos, EntityType::Item, i);
    }
  }
}

void pushBrushEntities(const Domain::Tile &tile, const Domain::Position &pos,
                       const Brushes::IBrush &brush,
                       const Brushes::BrushRegistry &reg,
                       std::vector<EntityId> &out) {
  const bool isCarpet = brush.getType() == Brushes::BrushType::Carpet;
  const auto &items = tile.getItems();
  for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
    if (!items[i]) {
      continue;
    }
    if (isCarpet && Brushes::Helpers::isItemGroundBorder(items[i].get(), reg)) {
      continue;
    }
    if (brush.ownsItem(items[i].get())) {
      out.emplace_back(pos, EntityType::Item, i);
    }
  }
}

template <typename Pred>
void runCardinalBfs(const Domain::ChunkedMap &map, const Bounds &bounds,
                    const Domain::Position &start, Pred &&matches,
                    BucketRegionResult &out) {
  if (!inBounds(bounds, start.x, start.y)) {
    out.viewport_clipped = true;
    return;
  }
  std::queue<Domain::Position> q;
  out.target_bitset.insert(start.x, start.y);
  q.push(start);
  while (!q.empty()) {
    const Domain::Position cur = q.front();
    q.pop();
    out.tiles.push_back(cur);
    for (const auto &[dx, dy] : kFillCardinalDirs) {
      const int64_t nx64 = static_cast<int64_t>(cur.x) + dx;
      const int64_t ny64 = static_cast<int64_t>(cur.y) + dy;
      if (!fitsI32(nx64) || !fitsI32(ny64)) {
        continue;
      }
      const int32_t nx = static_cast<int32_t>(nx64);
      const int32_t ny = static_cast<int32_t>(ny64);
      if (!withinMapBounds(map, nx, ny, start.z)) {
        continue;
      }
      if (!inBounds(bounds, nx, ny)) {
        if (matches(map.getTile(nx, ny, start.z))) {
          out.viewport_clipped = true;
        }
        continue;
      }
      if (out.target_bitset.contains(nx, ny)) {
        continue;
      }
      if (!matches(map.getTile(nx, ny, start.z))) {
        continue;
      }
      if (out.target_bitset.insert(nx, ny)) {
        q.push({nx, ny, start.z});
      }
    }
  }
}

void collectRoomFloorInBounds(const Domain::ChunkedMap &map,
                              const Brushes::BrushRegistry *reg,
                              const Services::ClientDataService *cd,
                              const Bounds &bounds,
                              const Domain::Position &start,
                              bool matchSameGround, BucketRegionResult &out) {
  const Domain::Tile *st = map.getTile(start);
  if (!st || !st->hasGround() || isWallOrDoorTile(*st, reg, cd)) {
    return;
  }
  const auto *startGb =
      (matchSameGround && reg)
          ? Brushes::GroundBrush::resolveGroundBrush(*reg, *st)
          : nullptr;
  const uint16_t startRaw =
      (matchSameGround && !startGb)
          ? static_cast<uint16_t>(st->getGround()->getServerId())
          : 0u;
  if (matchSameGround) {
    out.source_ground_brush = startGb;
    out.raw_ground_id = startRaw;
    out.guard_match = BucketGuardMatch::RoomFloorSameGround;
  } else {
    out.guard_match = BucketGuardMatch::RoomFloorAnyGround;
  }
  auto match = [&](const Domain::Tile *t) {
    if (!t || !t->hasGround() || isWallOrDoorTile(*t, reg, cd)) {
      return false;
    }
    if (!matchSameGround) {
      return true;
    }
    if (startGb && reg) {
      return Brushes::GroundBrush::resolveGroundBrush(*reg, *t) == startGb;
    }
    return (!reg || !Brushes::GroundBrush::resolveGroundBrush(*reg, *t)) &&
           static_cast<uint16_t>(t->getGround()->getServerId()) == startRaw;
  };
  runCardinalBfs(map, bounds, start, match, out);
}

uint32_t roomAccentForBrush(const Brushes::IBrush &brush,
                            bool eraseMode) noexcept {
  const uint32_t col = roomOverlayColorArgb(brush, eraseMode);
  return col != 0u ? ((col & 0x00FFFFFFu) | 0xFF000000u)
                   : (eraseMode ? kEraseAccent : kGroundAccent);
}

uint32_t resolveSelectionMaskAccent(const Brushes::IBrush &brush,
                                    bool eraseMode) noexcept {
  const auto type = brush.getType();
  if (type == Brushes::BrushType::House || type == Brushes::BrushType::Flag ||
      type == Brushes::BrushType::Zone) {
    return roomAccentForBrush(brush, eraseMode);
  }
  if (eraseMode) {
    return kEraseAccent;
  }
  if (type == Brushes::BrushType::Wall) {
    return kWallAccent;
  }
  if (type == Brushes::BrushType::Carpet || type == Brushes::BrushType::Table ||
      type == Brushes::BrushType::WallDecoration) {
    return kSurfaceAccent;
  }
  if (type == Brushes::BrushType::Doodad) {
    return kDoodadAccent;
  }
  return kGroundAccent;
}

bool itemOwnedBySurfaceType(const Domain::Item &item,
                            const Brushes::BrushRegistry &reg,
                            Brushes::BrushType type) {
  const auto *resolved =
      Brushes::Helpers::resolveAlignedBrushForItem(&item, reg, type);
  return resolved != nullptr && resolved->ownsItem(&item);
}

bool isEraserProtected(const Domain::Item *item,
                       const Brushes::BrushRegistry *reg, bool leaveUnique,
                       bool superErase) {
  if (!item) {
    return true;
  }
  if (leaveUnique && item->hasSpecialAttributes()) {
    return true;
  }
  return !superErase && leaveUnique && reg &&
         reg->isRegisteredBorderItem(static_cast<uint16_t>(item->getServerId()));
}

bool matchesSelectionMaskTile(const BucketRegionInput &in,
                              const Domain::Position &p, const Domain::Tile *t,
                              bool isSurfaceType, bool leaveUnique, bool inView,
                              BucketRegionResult &out) {
  const auto type = in.brush->getType();
  if (type == Brushes::BrushType::Wall ||
      type == Brushes::BrushType::WallDecoration) {
    return t && tileHasBaseWall(*t, in.registry);
  }
  if (type == Brushes::BrushType::House || type == Brushes::BrushType::Flag ||
      type == Brushes::BrushType::Zone) {
    return t && t->hasGround() &&
           roomPredicateMatches(*in.map, *t, p, *in.brush, out.erase_mode);
  }
  if (type == Brushes::BrushType::Doodad) {
    return t && t->hasGround() &&
           !isWallOrDoorTile(*t, in.registry, in.client_data);
  }
  if (isSurfaceType) {
    if (!out.erase_mode) {
      const bool protectMountains =
          type == Brushes::BrushType::Carpet && in.brush_settings &&
          in.brush_settings->getProtectMountains();
      return t && t->hasGround() &&
             !(protectMountains &&
               Autoborder::isMountainStructureTile(*t, in.brush, in.registry,
                                                   in.client_data));
    }
    bool keep = false;
    if (t && in.registry) {
      const auto &items = t->getItems();
      for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
        if (items[i] &&
            itemOwnedBySurfaceType(*items[i], *in.registry, type)) {
          keep = true;
          if (inView) {
            out.target_entities.emplace_back(p, EntityType::Item, i);
          }
        }
      }
    }
    return keep;
  }
  if (type == Brushes::BrushType::Eraser) {
    bool keep = false;
    if (t) {
      const auto &items = t->getItems();
      for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
        if (!isEraserProtected(items[i].get(), in.registry, leaveUnique,
                               out.super_erase)) {
          keep = true;
          if (inView) {
            out.target_entities.emplace_back(p, EntityType::Item, i);
          }
        }
      }
      if (out.super_erase && t->hasGround() &&
          !(leaveUnique && t->getGround()->hasSpecialAttributes())) {
        keep = true;
        if (inView) {
          out.target_entities.emplace_back(p, EntityType::Ground, 0u);
        }
      }
    }
    return keep;
  }
  return true;
}

void collectWallOrDecoRegion(const BucketRegionInput &in, const Bounds &bounds,
                             const Domain::Tile *st, BucketRegionResult &out) {
  const auto type = in.brush->getType();
  out.is_ground_like = false;
  out.badge_accent_argb =
      (type == Brushes::BrushType::Wall)
          ? kWallAccent
          : (out.erase_mode ? kEraseAccent : kSurfaceAccent);

  const Brushes::WallBrush *srcWall = nullptr;
  if (type == Brushes::BrushType::Wall && st) {
    const auto &items = st->getItems();
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
      if (*it &&
          (srcWall = resolveBaseWallBrush(**it, *in.registry)) != nullptr) {
        break;
      }
    }
  }
  if (type == Brushes::BrushType::Wall && (!srcWall || srcWall == in.brush)) {
    out.badge_text = std::format(
        "Wall Swap ({}): hover another wall | Esc: Cancel",
        in.brush->getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  auto pred = [&](const Domain::Tile *t) {
    if (!t) {
      return false;
    }
    if (type == Brushes::BrushType::WallDecoration) {
      return tileHasBaseWall(*t, in.registry);
    }
    for (const auto &it : t->getItems()) {
      if (it && (resolveBaseWallBrush(*it, *in.registry) == srcWall ||
                 srcWall->ownsItem(it.get()))) {
        return true;
      }
    }
    return false;
  };
  if (!pred(st)) {
    out.badge_text = std::format("Wall Deco ({}): hover a wall | Esc: Cancel",
                                 in.brush->getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  runCardinalBfs(*in.map, bounds, in.cursor_pos, pred, out);
  out.source_surface_brush = srcWall;
  out.guard_match = (type == Brushes::BrushType::Wall)
                        ? BucketGuardMatch::WallBrush
                        : BucketGuardMatch::WallAny;
  for (const auto &p : out.tiles) {
    if (const auto *t = in.map->getTile(p)) {
      pushWallEntities(*t, p, *in.registry, srcWall, out.target_entities);
    }
  }
  out.valid = !out.target_entities.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    const char *verb = (type == Brushes::BrushType::Wall)
                           ? "Swap"
                           : (out.erase_mode ? "Clear Deco" : "Deco Fill");
    out.badge_text = std::format("{} -> {} ({}{} walls)", verb,
                                 in.brush->getName(), out.total_matched_count,
                                 out.viewport_clipped ? "+" : "");
  }
}

void collectSurfaceRegion(const BucketRegionInput &in, const Bounds &bounds,
                          const Domain::Tile *st, BucketRegionResult &out) {
  const auto type = in.brush->getType();
  const char *label = (type == Brushes::BrushType::Carpet) ? "Carpet" : "Table";
  const char *noun = (type == Brushes::BrushType::Carpet) ? "carpet" : "table";

  if (!out.erase_mode && !hasDrawableSurfaceItems(*in.brush)) {
    out.badge_text = std::format("{} ({}): no drawable items | Esc: Cancel",
                                 label, in.brush->getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  const auto *src = resolveTopSurfaceBrush(st, *in.registry, type);
  out.source_surface_brush = src;
  out.badge_accent_argb = out.erase_mode ? kEraseAccent : kSurfaceAccent;
  if (out.erase_mode && !src) {
    out.badge_text =
        std::format("Erase {}: hover a {} | Esc: Cancel", label, noun);
    out.badge_accent_argb = kInfoAccent;
    return;
  }
  if (!out.erase_mode && (!src || src == in.brush)) {
    out.badge_text = std::format(
        "{} Swap ({}): hover another {} or select tiles | Esc: Cancel", label,
        in.brush->getName(), noun);
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  out.is_ground_like = false;
  out.guard_match = BucketGuardMatch::SurfaceBrush;
  if (!out.erase_mode) {
    out.visual_kind = BucketVisualKind::BorderSwap;
  }
  runCardinalBfs(
      *in.map, bounds, in.cursor_pos,
      [src, reg = in.registry](const Domain::Tile *t) {
        return tileHasExactSurfaceBrush(t, *src, *reg);
      },
      out);
  for (const auto &p : out.tiles) {
    if (const auto *t = in.map->getTile(p)) {
      pushBrushEntities(*t, p, *src, *in.registry, out.target_entities);
    }
  }
  out.valid = !out.target_entities.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    out.badge_text = std::format(
        "{} {} -> {} ({}{} tiles)", out.erase_mode ? "Erase" : "Swap", label,
        in.brush->getName(), out.total_matched_count,
        out.viewport_clipped ? "+" : "");
  }
}

void collectDoodadRegion(const BucketRegionInput &in, const Bounds &bounds,
                         BucketRegionResult &out) {
  const auto *db = static_cast<const Brushes::DoodadBrush *>(in.brush);
  const bool useCustom =
      in.brush_settings && in.brush_settings->getUseCustomThickness();
  const float thick =
      useCustom
          ? std::clamp(in.brush_settings->getCustomThicknessMod(), 0.0f, 1.0f)
          : std::clamp(db->getThickness(), 0.0f, 1.0f);
  if (!out.erase_mode && thick <= 0.0f &&
      (useCustom || db->getThicknessDenominator() > 0)) {
    out.badge_text = std::format("Scatter ({}): thickness is 0% | Esc: Cancel",
                                 db->getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }
  out.is_ground_like = true;
  out.badge_accent_argb = out.erase_mode ? kEraseAccent : kDoodadAccent;
  collectRoomFloorInBounds(*in.map, in.registry, in.client_data, bounds,
                           in.cursor_pos, true, out);
  out.valid = !out.tiles.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    out.badge_text = std::format("{} -> {} ({}{} tiles)",
                                 out.erase_mode ? "Clear" : "Scatter",
                                 db->getName(), out.total_matched_count,
                                 out.viewport_clipped ? "+" : "");
  }
}

void collectEraserRegion(const BucketRegionInput &in, const Bounds &bounds,
                         const Domain::Tile *st, BucketRegionResult &out) {
  out.erase_mode = true;
  out.super_erase = in.erase_mode;
  out.badge_accent_argb = kEraseAccent;
  const bool leaveUnique =
      !in.brush_settings || in.brush_settings->getEraserLeaveUniqueItems();
  uint32_t matchId = 0;
  bool matchGround = false;
  if (!resolveTopEraserTarget(st, in.registry, leaveUnique, out.super_erase,
                              matchId, matchGround)) {
    out.badge_text = "Eraser Fill: hover an item to clear | Esc: Cancel";
    out.badge_accent_argb = kInfoAccent;
    return;
  }
  out.source_match_item_id = matchId;
  out.source_match_ground = matchGround;
  out.is_ground_like = matchGround;
  out.guard_match = matchGround ? BucketGuardMatch::EraserGround
                                : BucketGuardMatch::EraserItem;
  runCardinalBfs(
      *in.map, bounds, in.cursor_pos,
      [&](const Domain::Tile *t) {
        if (!t) {
          return false;
        }
        if (matchGround) {
          return t->hasGround() && t->getGround()->getServerId() == matchId &&
                 !(leaveUnique && t->getGround()->hasSpecialAttributes());
        }
        for (const auto &it : t->getItems()) {
          if (it && it->getServerId() == matchId &&
              !(leaveUnique && it->hasSpecialAttributes())) {
            return true;
          }
        }
        return false;
      },
      out);
  if (!matchGround) {
    for (const auto &p : out.tiles) {
      const auto *t = in.map->getTile(p);
      if (!t) {
        continue;
      }
      const auto &items = t->getItems();
      for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
        if (items[i] && items[i]->getServerId() == matchId &&
            !(leaveUnique && items[i]->hasSpecialAttributes())) {
          out.target_entities.emplace_back(p, EntityType::Item, i);
        }
      }
    }
  }
  out.valid = matchGround ? !out.tiles.empty() : !out.target_entities.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    out.badge_text = std::format("{} ({}{} tiles)",
                                 out.super_erase ? "Super-Erase" : "Erase",
                                 out.total_matched_count,
                                 out.viewport_clipped ? "+" : "");
  }
}

void collectRoomOverlayRegion(const BucketRegionInput &in, const Bounds &bounds,
                              BucketRegionResult &out) {
  const auto type = in.brush->getType();
  out.is_ground_like = true;
  if (type == Brushes::BrushType::House) {
    const uint32_t hid =
        static_cast<const Brushes::HouseBrush *>(in.brush)->getHouseId();
    if (hid == 0 && !out.erase_mode) {
      out.badge_text = "Bucket (House): select a house first";
      out.badge_accent_argb = kInfoAccent;
      return;
    }
  } else if (type == Brushes::BrushType::Zone) {
    if (in.map->getFormatProfile().zone_system_id.empty()) {
      out.badge_text = "Zones unsupported for this map format";
      out.badge_accent_argb = 0xFFFF8866u;
      return;
    }
    const uint16_t zid =
        static_cast<const Brushes::ZoneBrush *>(in.brush)->getZoneId();
    out.erase_mode = (zid == 0 || out.erase_mode);
    out.visual_kind = out.erase_mode ? BucketVisualKind::EraseFill
                                     : BucketVisualKind::NormalFill;
  }

  if (type == Brushes::BrushType::House || type == Brushes::BrushType::Flag ||
      type == Brushes::BrushType::Zone) {
    collectRoomFloorInBounds(*in.map, in.registry, in.client_data, bounds,
                             in.cursor_pos, false, out);
    std::erase_if(out.tiles, [&](const Domain::Position &p) {
      const auto *t = in.map->getTile(p);
      return !t || !roomPredicateMatches(*in.map, *t, p, *in.brush,
                                         out.erase_mode);
    });
    out.badge_accent_argb = roomAccentForBrush(*in.brush, out.erase_mode);
  }

  out.target_bitset.reset(bounds);
  for (const auto &p : out.tiles) {
    out.target_bitset.insert(p.x, p.y);
  }
  out.valid = !out.tiles.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    out.badge_text = std::format("{} -> {} ({}{} tiles)",
                                 out.erase_mode ? "Clear" : "Fill",
                                 in.brush->getName(), out.total_matched_count,
                                 out.viewport_clipped ? "+" : "");
  }
}

} // namespace

bool roomPredicateMatches(const Domain::ChunkedMap &map, const Domain::Tile &t,
                          const Domain::Position &p,
                          const Brushes::IBrush &brush, bool eraseMode) {
  const auto type = brush.getType();
  if (type == Brushes::BrushType::House) {
    const uint32_t hid =
        static_cast<const Brushes::HouseBrush &>(brush).getHouseId();
    return eraseMode
               ? (t.getHouseId() != 0 && (hid == 0 || t.getHouseId() == hid))
               : (t.getHouseId() != hid);
  }
  if (type == Brushes::BrushType::Flag) {
    const auto flag = static_cast<const Brushes::FlagBrush &>(brush).getFlag();
    return eraseMode ? t.hasFlag(flag) : !t.hasFlag(flag);
  }
  if (type == Brushes::BrushType::Zone) {
    const auto &zb = static_cast<const Brushes::ZoneBrush &>(brush);
    const bool er = eraseMode || zb.getZoneId() == 0;
    const auto *zstore = map.getZoneStore();
    return (er ? (zstore != nullptr) : zb.canDraw(map, p)) &&
           zoneNeedsChange(zstore, p, zb.getZoneId(), er);
  }
  return false;
}

void collectSelectionMaskedRegion(const BucketRegionInput &in,
                                  const Bounds &bounds,
                                  BucketRegionResult &out) {
  auto mask = normalizeSelectionMask(in.selection_mask);
  out.selection_masked = true;
  if (!isCursorInsideSelectionMask(in.cursor_pos, mask)) {
    out.outside_selection_mask = true;
    out.badge_text = std::format(
        "Selection mask active ({} tiles) | Click inside or Esc to clear",
        mask.size());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  const auto type = in.brush->getType();
  const bool isZoneClear =
      (type == Brushes::BrushType::Zone &&
       static_cast<const Brushes::ZoneBrush *>(in.brush)->getZoneId() == 0);
  out.erase_mode =
      in.erase_mode || type == Brushes::BrushType::Eraser || isZoneClear;
  out.super_erase = (type == Brushes::BrushType::Eraser && in.erase_mode);
  out.visual_kind = out.erase_mode ? BucketVisualKind::EraseFill
                                   : BucketVisualKind::NormalFill;
  out.badge_accent_argb = resolveSelectionMaskAccent(*in.brush, out.erase_mode);

  const bool isSurfaceType =
      (type == Brushes::BrushType::Carpet || type == Brushes::BrushType::Table);
  out.is_ground_like =
      (type == Brushes::BrushType::Ground ||
       type == Brushes::BrushType::House || type == Brushes::BrushType::Flag ||
       type == Brushes::BrushType::Zone || type == Brushes::BrushType::Doodad ||
       (isSurfaceType && !out.erase_mode));

  if (type == Brushes::BrushType::House && !out.erase_mode &&
      static_cast<const Brushes::HouseBrush *>(in.brush)->getHouseId() == 0) {
    out.badge_text = "Bucket (House): select a house first";
    out.badge_accent_argb = kInfoAccent;
    return;
  }
  if (type == Brushes::BrushType::Zone &&
      in.map->getFormatProfile().zone_system_id.empty()) {
    out.badge_text = "Zones unsupported for this map format";
    out.badge_accent_argb = 0xFFFF8866u;
    return;
  }
  if (isSurfaceType && !out.erase_mode && !hasDrawableSurfaceItems(*in.brush)) {
    const char *label =
        (type == Brushes::BrushType::Carpet) ? "Carpet" : "Table";
    out.badge_text = std::format("{} ({}): no drawable items | Esc: Cancel",
                                 label, in.brush->getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  const bool leaveUnique =
      !in.brush_settings || in.brush_settings->getEraserLeaveUniqueItems();
  for (const auto &p : mask) {
    if (!withinMapBounds(*in.map, p.x, p.y, p.z)) {
      continue;
    }
    const auto *t = in.map->getTile(p);
    const size_t entBefore = out.target_entities.size();
    const bool inView = (p.z == in.cursor_pos.z && inBounds(bounds, p.x, p.y));
    if (!matchesSelectionMaskTile(in, p, t, isSurfaceType, leaveUnique, inView,
                                  out)) {
      out.target_entities.resize(entBefore);
      continue;
    }
    ++out.total_matched_count;
    if (inView) {
      out.target_bitset.insert(p.x, p.y);
      out.tiles.push_back(p);
      if (type == Brushes::BrushType::Ground && (!t || !t->hasGround())) {
        out.has_synthetic_void_tiles = true;
        out.synthetic_solid_tiles.push_back(p);
      }
      if (!out.is_ground_like && t &&
          (type == Brushes::BrushType::Wall ||
           type == Brushes::BrushType::WallDecoration)) {
        pushWallEntities(*t, p, *in.registry, nullptr, out.target_entities);
      }
    }
  }
  out.valid = out.total_matched_count > 0;
  if (out.valid) {
    out.badge_text = std::format(
        "{} Selection -> {} ({} tiles)", out.erase_mode ? "Clear" : "Fill",
        in.brush->getName(), out.total_matched_count);
  }
}

void collectNonGroundRegion(const BucketRegionInput &in, const Bounds &bounds,
                            BucketRegionResult &out) {
  const auto type = in.brush->getType();
  const auto *st = in.map->getTile(in.cursor_pos);
  out.erase_mode = in.erase_mode || type == Brushes::BrushType::Eraser;
  out.visual_kind = out.erase_mode ? BucketVisualKind::EraseFill
                                   : BucketVisualKind::NormalFill;

  if (type == Brushes::BrushType::Wall ||
      type == Brushes::BrushType::WallDecoration) {
    collectWallOrDecoRegion(in, bounds, st, out);
    return;
  }
  if (type == Brushes::BrushType::Carpet || type == Brushes::BrushType::Table) {
    collectSurfaceRegion(in, bounds, st, out);
    return;
  }
  if (type == Brushes::BrushType::Doodad) {
    collectDoodadRegion(in, bounds, out);
    return;
  }
  if (type == Brushes::BrushType::Eraser) {
    collectEraserRegion(in, bounds, st, out);
    return;
  }
  collectRoomOverlayRegion(in, bounds, out);
}

} // namespace MapEditor::Services::Map::Fill::BucketInternal
