#include "UI/Helpers/BrushTooltipCollector.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "Domain/Tile.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/ClientDataService.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <unordered_set>

namespace MapEditor::UI {
namespace {

using Brushes::BrushType;

void appendUniqueId(std::vector<uint32_t> &out, uint32_t id) {
  if (id != 0 && std::ranges::find(out, id) == out.end()) out.push_back(id);
}

struct BrushMetaDescriptor {
  std::string_view kind;
  TooltipCardAccent accent;
  TooltipHeaderBadge badge;
};

[[nodiscard]] BrushMetaDescriptor
describeBrush(const Brushes::IBrush &brush) noexcept {
  using Acc = TooltipCardAccent;
  using Bdg = TooltipHeaderBadge;
  switch (brush.getType()) {
  case BrushType::Raw:            return {"RAW", Acc::Default, Bdg::None};
  case BrushType::Ground:         return {"Ground", Acc::Ground, Bdg::None};
  case BrushType::WallDecoration: return {"Wall decoration", Acc::WallDecoration, Bdg::None};
  case BrushType::Wall:           return {"Wall", Acc::Wall, Bdg::None};
  case BrushType::Door:           return {"Door", Acc::Door, Bdg::None};
  case BrushType::Doodad:         return {"Doodad", Acc::Doodad, Bdg::None};
  case BrushType::Carpet:         return {"Carpet", Acc::Carpet, Bdg::None};
  case BrushType::Border:         return {"Border", Acc::Border, Bdg::None};
  case BrushType::Table:          return {"Table", Acc::Table, Bdg::None};
  case BrushType::Creature:       return {"Creature", Acc::Default, Bdg::None};
  case BrushType::Spawn:          return {"Spawn", Acc::Default, Bdg::Spawn};
  case BrushType::House:          return {"House", Acc::Default, Bdg::House};
  case BrushType::HouseExit:      return {"House exit", Acc::Default, Bdg::HouseExit};
  case BrushType::Waypoint:       return {"Waypoint", Acc::Default, Bdg::Waypoint};
  case BrushType::TownTemple:     return {"Town temple", Acc::Default, Bdg::TownTemple};
  case BrushType::Zone:           return {"Zone", Acc::Default, Bdg::None};
  case BrushType::OptionalBorder: return {"Optional border", Acc::Ground, Bdg::OptionalBorder};
  case BrushType::Eraser:         return {"Eraser", Acc::Default, Bdg::Eraser};
  case BrushType::Placeholder:    return {"Placeholder", Acc::Default, Bdg::None};
  case BrushType::Flag:
    if (const auto *fb = dynamic_cast<const Brushes::FlagBrush *>(&brush)) {
      switch (fb->getFlag()) {
      case Domain::TileFlag::ProtectionZone: return {"Flag", Acc::Default, Bdg::ZonePZ};
      case Domain::TileFlag::NoPvp:          return {"Flag", Acc::Default, Bdg::ZoneNoPvP};
      case Domain::TileFlag::NoLogout:       return {"Flag", Acc::Default, Bdg::ZoneNoLogout};
      case Domain::TileFlag::PvpZone:        return {"Flag", Acc::Default, Bdg::ZonePvP};
      default: break;
      }
    }
    return {"Flag", Acc::Default, Bdg::None};
  }
  return {{}, Acc::Default, Bdg::None};
}

[[nodiscard]] uint32_t resolvePreviewDescriptorServerId(
    const Brushes::IBrush &brush, const Services::ClientDataService *cd) {
  const auto desc = brush.getPreviewDescriptor();
  if (desc.kind == Brushes::BrushPreviewKind::ServerItem && desc.numericId != 0) {
    return desc.numericId;
  }
  if (desc.kind == Brushes::BrushPreviewKind::ClientItem && desc.numericId != 0 && cd) {
    if (const auto *it = cd->getItemTypeByClientId(desc.numericId)) return it->server_id;
  }
  return 0;
}

[[nodiscard]] TooltipItemFlagFacts
flagFactsOf(const Domain::ItemType &it) noexcept {
  using F = Domain::ItemFlag;
  const auto has = [&](F flag) noexcept { return it.hasFlag(flag); };
  TooltipItemFlagFacts f;
  f.unpassable = has(F::Unpassable);       f.moveable = has(F::Moveable);
  f.pickupable = has(F::Pickupable);       f.stackable = has(F::Stackable);
  f.blockMissiles = has(F::BlockMissiles); f.blockPathfinder = has(F::BlockPathfinder);
  f.floorChangeDown = it.floor_change_down || has(F::FloorChangeDown);
  f.floorChangeNorth = it.floor_change_north || it.floor_change_north_ex || has(F::FloorChangeNorth);
  f.floorChangeSouth = it.floor_change_south || it.floor_change_south_ex || has(F::FloorChangeSouth);
  f.floorChangeEast = it.floor_change_east || it.floor_change_east_ex || has(F::FloorChangeEast);
  f.floorChangeWest = it.floor_change_west || it.floor_change_west_ex || has(F::FloorChangeWest);
  f.floorChange = it.floor_change || has(F::FloorChange);
  f.isContainer = it.isContainer();        f.isTeleport = it.isTeleport();
  f.isMagicField = it.isMagicField();      f.isBed = it.isBed();
  f.isDepot = it.isDepot();                f.isMailbox = it.isMailbox();
  f.isTrashHolder = it.isTrashHolder();    f.isFluidContainer = it.isFluidContainer();
  f.isPodium = it.isPodium();              f.isDoor = it.isDoor();
  f.isKey = it.isKey();
  f.hasElevation = has(F::HasElevation) || it.elevation > 0;
  f.fullTile = has(F::FullTile);           f.readable = has(F::CanReadText);
  f.writeable = has(F::CanWriteText);      f.forceUse = has(F::ForceUse);
  f.distRead = has(F::AllowDistRead);      f.rotatable = has(F::Rotatable);
  f.hangable = has(F::IsHangable);         f.hookSouth = has(F::HookSouth);
  f.hookEast = has(F::HookEast);
  f.decays = it.decays() && !has(F::CanNotDecay);
  return f;
}

void populateVisualFacts(const Domain::ItemType *item, uint32_t &outClientId,
                         TooltipItemVisualFacts &out) {
  out = {};
  outClientId = 0;
  if (!item) return;
  outClientId = item->client_id;
  if (item->light_level > 0 || item->light_color > 0) {
    out.hasLight = true;
    out.lightIntensity = item->light_level;
    out.lightColor = item->light_color;
    if (item->light_color < 216) {
      uint8_t r = 0, g = 0, b = 0;
      Rendering::LightColorPalette::from8bit(item->light_color, r, g, b);
      out.lightSwatch = TooltipColorSwatch{r, g, b};
    }
  }
  if (item->minimap_color != 0 && item->minimap_color <= 255) {
    const auto mm = static_cast<uint8_t>(item->minimap_color);
    out.hasMinimapColor = true;
    out.minimapColor = mm;
    if (Domain::MinimapColorTable::isVisible(mm)) {
      uint8_t r = 0, g = 0, b = 0;
      Domain::MinimapColorTable::getRGB(mm, r, g, b);
      out.minimapSwatch = TooltipColorSwatch{r, g, b};
    }
  }
}

void collectRotateChain(uint32_t rootId, const Services::ClientDataService *cd,
                        std::vector<uint32_t> &out) {
  out.clear();
  if (rootId == 0 || !cd) return;
  uint32_t cur = rootId;
  for (int step = 0; step < 16; ++step) {
    const Domain::ItemType *item = cd->getItemTypeByServerId(cur);
    if (!item || item->rotateTo == 0) break;
    const uint32_t nextId = item->rotateTo;
    if (nextId == rootId || std::ranges::find(out, nextId) != out.end()) break;
    out.push_back(nextId);
    cur = nextId;
  }
}

[[nodiscard]] TooltipDecaySummary
collectDecaySummary(uint32_t rootId, const Services::ClientDataService *cd) {
  if (rootId == 0 || !cd) return {};
  return resolveTooltipDecaySummary(
      rootId, [cd](uint32_t itemId) -> TooltipDecayNodeInfo {
        const Domain::ItemType *item = cd->getItemTypeByServerId(itemId);
        if (!item) return {};
        TooltipDecayNodeInfo info{.exists = true};
        info.hasDecaysFlag =
            item->decays() && !item->hasFlag(Domain::ItemFlag::CanNotDecay);
        if (info.hasDecaysFlag && (item->decay_target_known || item->decayTo != 0)) {
          info.configured = true;
          info.targetKnown = true;
          info.targetId = item->decayTo;
          info.durationKnown = (item->decayDuration > 0);
          info.durationSeconds = item->decayDuration;
        }
        return info;
      });
}

[[nodiscard]] TooltipSpriteSpan
querySpanForItem(uint32_t itemId, const TooltipCollectContext &ctx) {
  const auto *item = (itemId != 0 && ctx.clientData) ? ctx.clientData->getItemTypeByServerId(itemId) : nullptr;
  if (!item) return {};
  if (ctx.spriteFactory) {
    const auto s = ctx.spriteFactory->queryItemSpriteGridSpan(*item, item->isHangable());
    return {std::max<int>(1, s.spanX), std::max<int>(1, s.spanY), s.offsetX, s.offsetY};
  }
  return {std::max<int>(1, item->width), std::max<int>(1, item->height),
          item->draw_offset_x, item->draw_offset_y};
}

[[nodiscard]] std::optional<std::array<uint32_t, 13>>
tryExtractBorderTiles(const Brushes::BorderBlock &block) {
  std::array<uint32_t, 13> tiles{};
  bool any = false;
  for (size_t i = 1; i < 13; ++i) {
    tiles[i] = block.getPrimaryItem(static_cast<Brushes::EdgeType>(i));
    any = any || (tiles[i] != 0);
  }
  return any ? std::optional(tiles) : std::nullopt;
}

[[nodiscard]] bool isWildcardBorderRule(const Brushes::GroundBrush::BorderRule &r) {
  if (r.targetNone) return false;
  if (r.targetName.empty()) return true;
  const std::string n = Brushes::GroundBrush::normalizeName(r.targetName);
  return n.empty() || n == "all" || n == "*";
}

[[nodiscard]] uint32_t fallbackPrimaryId(const Brushes::IBrush &b,
                                         const TooltipBrushFacts &out,
                                         const TooltipCollectContext &ctx) {
  return !out.variantIds.empty() ? out.variantIds.front()
                                 : resolvePreviewDescriptorServerId(b, ctx.clientData);
}

template <size_t N>
void collectAlignedFrontItems(
    const std::array<std::vector<std::pair<uint16_t, uint32_t>>, N> &byAlign,
    std::array<uint32_t, N> &outAligns, std::vector<uint32_t> &outVariants) {
  for (size_t i = 0; i < N; ++i) {
    if (byAlign[i].empty()) continue;
    uint32_t picked = Brushes::Helpers::selectFirstPositiveItem(byAlign[i]);
    if (picked == 0) {
      for (const auto &[id, chance] : byAlign[i]) {
        (void)chance;
        if (id != 0) {
          picked = id;
          break;
        }
      }
    }
    outAligns[i] = picked;
    for (const auto &entry : byAlign[i]) appendUniqueId(outVariants, entry.first);
  }
}

void collectGroundFacts(const Brushes::GroundBrush &gb, const TooltipCollectContext &ctx,
                        TooltipBrushFacts &out) {
  const auto &groundItems = gb.getGroundItems();
  for (const auto &entry : groundItems) appendUniqueId(out.variantIds, entry.first);
  const uint32_t positiveId =
      Brushes::Helpers::selectFirstPositiveItem(groundItems);
  out.primaryItemId =
      positiveId != 0 ? positiveId : fallbackPrimaryId(gb, out, ctx);

  const Brushes::GroundBrush::BorderRule *chosen = nullptr;
  std::optional<std::array<uint32_t, 13>> chosenTiles;
  for (const auto &rule : gb.getBorderRules()) {
    auto tiles = tryExtractBorderTiles(rule.block);
    if (!tiles) continue;
    const bool chosenOuterWild = chosen && chosen->outer && isWildcardBorderRule(*chosen);
    if (!chosen || (rule.outer && isWildcardBorderRule(rule) && !chosenOuterWild)) {
      chosen = &rule;
      chosenTiles = tiles;
    }
  }
  if (chosen && chosenTiles) {
    out.defaultAutoborder = *chosenTiles;
    out.defaultAutoborderOuter = chosen->outer;
  }
  if (const auto &opt = gb.getOptionalBorder(); opt.has_value()) {
    out.optionalBorder = tryExtractBorderTiles(*opt);
  }
}

void collectWallFacts(const Brushes::WallBrush &wb, const TooltipCollectContext &ctx,
                      TooltipBrushFacts &out) {
  const auto &walls = wb.getWallNodes();
  const auto &doors = wb.getDoorNodes();
  std::unordered_set<uint32_t> seenDoors;
  uint32_t firstPositive = 0;
  for (size_t a = 0; a < Brushes::WallBrush::kWallAlignCount; ++a) {
    if (const auto &items = walls[a].getItems(); !items.empty()) {
      uint32_t positive = 0;
      for (const auto &[id, chance] : items) {
        if (id != 0 && chance > 0) {
          positive = id;
          break;
        }
      }
      if (firstPositive == 0 && positive != 0) {
        firstPositive = positive;
      }
      uint32_t picked = positive;
      if (picked == 0) {
        for (const auto &[id, chance] : items) {
          (void)chance;
          if (id != 0) {
            picked = id;
            break;
          }
        }
      }
      out.wallAlignments[a] = picked;
      out.wallAlignmentSpans[a] = querySpanForItem(picked, ctx);
      for (const auto &entry : items) appendUniqueId(out.variantIds, entry.first);
    }
    for (const auto &door : doors[a]) {
      for (const uint32_t id : door.items) {
        if (id != 0 && seenDoors.insert(id).second) out.wallDoors.push_back(id);
      }
    }
  }
  out.primaryItemId =
      firstPositive != 0 ? firstPositive : fallbackPrimaryId(wb, out, ctx);
}

void collectDoodadFacts(const Brushes::DoodadBrush &db, const TooltipCollectContext &ctx,
                        TooltipBrushFacts &out) {
  const auto &alts = db.getAlternatives();
  for (size_t altIdx = 0; altIdx < alts.size(); ++altIdx) {
    for (const auto &s : alts[altIdx].getSingleItems()) {
      appendUniqueId(out.variantIds, s.itemId);
      appendUniqueId(out.doodadSingleIds, s.itemId);
    }
    for (const auto &comp : alts[altIdx].getComposites()) {
      TooltipCompositePreview preview{.alternativeIndex = static_cast<int>(altIdx)};
      for (const auto &tile : comp.tiles) {
        for (const auto &item : tile.items) {
          if (item.itemId == 0) continue;
          appendUniqueId(out.variantIds, item.itemId);
          const auto sp = querySpanForItem(item.itemId, ctx);
          preview.cells.push_back({tile.dx, tile.dy, item.itemId, sp.x, sp.y,
                                   tile.dz, sp.offsetX, sp.offsetY});
        }
      }
      if (!preview.cells.empty()) out.doodadComposites.push_back(std::move(preview));
    }
  }
  out.primaryItemId = fallbackPrimaryId(db, out, ctx);
}

void collectDoorFacts(const Brushes::DoorBrush &db, const TooltipCollectContext &ctx,
                      TooltipBrushFacts &out) {
  const Brushes::DoorType dt = db.getDoorType();
  if (ctx.brushRegistry) {
    for (const Brushes::IBrush *entry : ctx.brushRegistry->getAllBrushes()) {
      const auto *wb = dynamic_cast<const Brushes::WallBrush *>(entry);
      if (!wb) continue;
      for (const auto &alignDoors : wb->getDoorNodes()) {
        for (const auto &door : alignDoors) {
          if (door.type == dt) {
            for (const uint32_t id : door.items) appendUniqueId(out.variantIds, id);
          }
        }
      }
    }
  } else {
    std::vector<uint16_t> owned;
    db.collectOwnedItemIds(owned);
    for (const uint16_t id : owned) appendUniqueId(out.variantIds, id);
  }
  out.primaryItemId = fallbackPrimaryId(db, out, ctx);
}

[[nodiscard]] std::string collectBorderUsedBySummary(
    uint32_t borderId, const Brushes::BrushRegistry *registry) {
  if (borderId == 0 || !registry) {
    return {};
  }
  const auto matches = registry->getGroundBrushesUsingBorder(borderId);
  if (matches.empty()) {
    return {};
  }

  std::vector<std::string> names;
  names.reserve(matches.size());
  std::unordered_set<std::string> seen;
  seen.reserve(matches.size());
  for (const auto *gb : matches) {
    if (gb && !gb->getName().empty() && seen.insert(gb->getName()).second) {
      names.push_back(gb->getName());
    }
  }
  if (names.empty()) {
    return {};
  }

  constexpr size_t kMaxShown = 4;
  constexpr size_t kMaxSummaryChars = 36;
  constexpr std::string_view kEllipsis = "...";

  auto truncateName = [](const std::string &name, size_t maxLen) {
    if (name.size() <= maxLen) {
      return name;
    }
    if (maxLen <= kEllipsis.size()) {
      return std::string(kEllipsis.substr(0, maxLen));
    }
    std::string out = name.substr(0, maxLen - kEllipsis.size());
    while (!out.empty() && out.back() == ' ') {
      out.pop_back();
    }
    out += kEllipsis;
    return out;
  };

  size_t shown = 1;
  size_t usedLen = names[0].size();
  const size_t limit = std::min(names.size(), kMaxShown);
  for (size_t i = 1; i < limit; ++i) {
    const size_t nextLen = usedLen + 2 + names[i].size();
    const size_t remaining = names.size() - (i + 1);
    const size_t suffixLen =
        remaining > 0 ? std::format(", +{} more", remaining).size() : 0;
    if (nextLen + suffixLen > kMaxSummaryChars) {
      break;
    }
    usedLen = nextLen;
    shown = i + 1;
  }

  const size_t remaining = names.size() - shown;
  const std::string suffix =
      remaining > 0 ? std::format(", +{} more", remaining) : std::string{};
  if (shown == 1) {
    const size_t firstBudget =
        kMaxSummaryChars > suffix.size() + kEllipsis.size()
            ? (kMaxSummaryChars - suffix.size())
            : kEllipsis.size();
    return truncateName(names[0], firstBudget) + suffix;
  }

  std::string summary = names[0];
  for (size_t i = 1; i < shown; ++i) {
    summary += ", ";
    summary += names[i];
  }
  summary += suffix;
  return summary;
}

void populateSearchContext(const TooltipCollectContext &ctx,
                           TooltipBrushFacts &out) {
  if (ctx.sourcePalette.empty() && ctx.sourceTileset.empty()) return;
  out.searchOriginLine =
      (!ctx.sourcePalette.empty() && !ctx.sourceTileset.empty())
          ? std::format("From: {} / {}", ctx.sourcePalette, ctx.sourceTileset)
          : std::format("From: {}", ctx.sourceTileset.empty() ? ctx.sourcePalette
                                                              : ctx.sourceTileset);
  if (ctx.showJumpHint) out.searchHintLine = "Double-click to jump";
}

void populateFlagsAndChains(const Services::ClientDataService *cd,
                            const Domain::ItemType *primaryOverride,
                            TooltipBrushFacts &out) {
  const Domain::ItemType *primaryItem = primaryOverride;
  if (!primaryItem && cd && out.primaryItemId != 0) {
    primaryItem = cd->getItemTypeByServerId(out.primaryItemId);
  }
  if (primaryItem) out.primaryFlags = flagFactsOf(*primaryItem);
  if (cd) {
    out.flagItems.reserve(out.variantIds.size());
    for (const uint32_t id : out.variantIds) {
      if (id == out.primaryItemId) continue;
      if (const auto *it = cd->getItemTypeByServerId(id)) out.flagItems.push_back(flagFactsOf(*it));
    }
  }
  populateVisualFacts(primaryItem, out.primaryClientId, out.visual);
  collectRotateChain(out.primaryItemId, cd, out.rotateToIds);
  for (const uint32_t vid : out.variantIds) {
    if (!out.rotateToIds.empty()) break;
    collectRotateChain(vid, cd, out.rotateToIds);
  }
  out.decay = collectDecaySummary(out.primaryItemId, cd);
  if (out.decay.status == TooltipDecayStatus::None ||
      (out.decay.status == TooltipDecayStatus::Unknown && out.decay.targetIds.empty())) {
    TooltipDecaySummary unknownFallback = out.decay;
    for (const uint32_t vid : out.variantIds) {
      TooltipDecaySummary cand = collectDecaySummary(vid, cd);
      if (cand.status == TooltipDecayStatus::None) continue;
      if (cand.status != TooltipDecayStatus::Unknown) {
        out.decay = std::move(cand);
        unknownFallback = {};
        break;
      }
      if (unknownFallback.status == TooltipDecayStatus::None) unknownFallback = std::move(cand);
    }
    if (unknownFallback.status == TooltipDecayStatus::Unknown &&
        out.decay.status == TooltipDecayStatus::None) {
      out.decay = std::move(unknownFallback);
    }
  }
}

[[nodiscard]] TooltipBrushFacts collectRawItemTooltipFacts(
    uint16_t serverItemId, const Domain::ItemType *cachedType,
    const TooltipCollectContext &ctx) {
  TooltipBrushFacts out{.kind = "RAW",
                        .accent = TooltipCardAccent::Default,
                        .headerBadge = TooltipHeaderBadge::None};
  populateSearchContext(ctx, out);
  out.primaryItemId = serverItemId;
  appendUniqueId(out.variantIds, out.primaryItemId);
  const Domain::ItemType *primaryOverride =
      cachedType
          ? cachedType
          : (ctx.clientData
                 ? ctx.clientData->getItemTypeByServerId(out.primaryItemId)
                 : nullptr);
  out.name = formatRawBrushTitle(out.primaryItemId, primaryOverride);
  const auto ind = Utils::resolveItemIndicator(primaryOverride, ctx.clientData,
                                               ctx.technicalItems);
  if (ind != Core::TileIndicatorType::None) {
    out.headerBadge = indicatorToTooltipBadge(ind);
  }
  populateFlagsAndChains(ctx.clientData, primaryOverride, out);
  return out;
}

} // namespace

TooltipBrushFacts collectBrushTooltipFacts(const Brushes::IBrush &brush,
                                           const TooltipCollectContext &ctx) {
  const BrushType type = brush.getType();
  if (type == BrushType::Raw) {
    if (const auto *raw = dynamic_cast<const Brushes::RawBrush *>(&brush)) {
      return collectRawItemTooltipFacts(raw->getItemId(), raw->getCachedType(),
                                        ctx);
    }
  }
  const auto meta = describeBrush(brush);
  TooltipBrushFacts out{.name = brush.getName(), .kind = std::string(meta.kind),
                        .accent = meta.accent, .headerBadge = meta.badge};
  populateSearchContext(ctx, out);
  const Domain::ItemType *primaryOverride = nullptr;

  switch (type) {
  case BrushType::Raw:
    break;
  case BrushType::Ground:
    if (const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(&brush)) collectGroundFacts(*gb, ctx, out);
    break;
  case BrushType::Wall:
  case BrushType::WallDecoration:
    if (const auto *wb = dynamic_cast<const Brushes::WallBrush *>(&brush)) collectWallFacts(*wb, ctx, out);
    break;
  case BrushType::Carpet:
    if (const auto *cb = dynamic_cast<const Brushes::CarpetBrush *>(&brush)) {
      collectAlignedFrontItems(cb->getItemsByEdge(), out.alignedBorderItems, out.variantIds);
      const uint32_t previewId = cb->getPreviewItemId();
      out.primaryItemId = previewId != 0 ? previewId : fallbackPrimaryId(*cb, out, ctx);
    }
    break;
  case BrushType::Border:
    if (const auto *bb = dynamic_cast<const Brushes::BorderBrush *>(&brush)) {
      collectAlignedFrontItems(bb->getItemsByEdge(), out.alignedBorderItems, out.variantIds);
      const uint32_t previewId = bb->getPreviewItemId();
      out.primaryItemId = previewId != 0 ? previewId : fallbackPrimaryId(*bb, out, ctx);
      out.borderUsedBy = collectBorderUsedBySummary(bb->getBorderId(), ctx.brushRegistry);
    }
    break;
  case BrushType::Table:
    if (const auto *tb = dynamic_cast<const Brushes::TableBrush *>(&brush)) {
      collectAlignedFrontItems(tb->getItemsByAlign(), out.tableAlignments, out.variantIds);
      const uint32_t previewId = tb->getPreviewItemId();
      out.primaryItemId = previewId != 0 ? previewId : fallbackPrimaryId(*tb, out, ctx);
    }
    break;
  case BrushType::Doodad:
    if (const auto *db = dynamic_cast<const Brushes::DoodadBrush *>(&brush)) collectDoodadFacts(*db, ctx, out);
    break;
  case BrushType::Door:
    if (const auto *db = dynamic_cast<const Brushes::DoorBrush *>(&brush)) collectDoorFacts(*db, ctx, out);
    break;
  case BrushType::Creature:
    return out; // 1:1 REDUX-WX: single South preview, 1-column card.
  default: {
    std::vector<uint16_t> related;
    brush.collectOwnedItemIds(related);
    for (const uint16_t id : related) appendUniqueId(out.variantIds, id);
    if (!out.variantIds.empty()) out.primaryItemId = out.variantIds.front();
    break;
  }
  }
  populateFlagsAndChains(ctx.clientData, primaryOverride, out);
  return out;
}

TooltipItemFacts collectItemTooltipFacts(uint32_t serverItemId,
                                         const Services::ClientDataService *cd) {
  TooltipItemFacts out{.serverId = serverItemId};
  const auto *item = (serverItemId != 0 && cd) ? cd->getItemTypeByServerId(serverItemId) : nullptr;
  if (!item) return out;
  out.name = item->name;
  out.flags = flagFactsOf(*item);
  populateVisualFacts(item, out.clientId, out.visual);
  collectRotateChain(serverItemId, cd, out.rotateToIds);
  out.decay = collectDecaySummary(serverItemId, cd);
  return out;
}

TooltipCardData buildTooltipCardForBrush(const Brushes::IBrush &brush,
                                         const TooltipCollectContext &ctx) {
  return buildBrushTooltipCardData(collectBrushTooltipFacts(brush, ctx));
}

TooltipCardData buildTooltipCardForRawItem(uint16_t serverItemId,
                                           const TooltipCollectContext &ctx) {
  return buildBrushTooltipCardData(
      collectRawItemTooltipFacts(serverItemId, nullptr, ctx));
}

TooltipCardData buildTooltipCardForItem(uint32_t serverItemId,
                                        const Services::ClientDataService *cd) {
  return buildItemTooltipCardData(collectItemTooltipFacts(serverItemId, cd));
}

} // namespace MapEditor::UI
