#include "Services/Replace/BrushAutoMatcher.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/RuleModel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {

namespace {

using namespace Brushes;
using namespace Domain::Replace;

[[nodiscard]] constexpr std::string_view doorTypeName(DoorType t) noexcept {
  constexpr std::array<std::string_view, 9> kNames = {
      "undefined", "archway", "normal", "locked", "quest", "magic", "normal_alt", "window", "hatch_window"};
  const auto i = static_cast<size_t>(t);
  return i < kNames.size() ? kNames[i] : "undefined";
}
[[nodiscard]] constexpr std::string_view edgeTypeName(EdgeType e) noexcept {
  constexpr std::array<std::string_view, 14> kNames = {
      "none", "n", "e", "s", "w", "cnw", "cne", "csw", "cse", "dnw", "dne", "dse", "dsw", "center"};
  const auto i = static_cast<size_t>(e);
  return i < kNames.size() ? kNames[i] : "none";
}
[[nodiscard]] constexpr std::string_view tableAlignName(TableAlign a) noexcept {
  constexpr std::array<std::string_view, 7> kNames = {
      "north", "south", "east", "west", "horizontal", "vertical", "alone"};
  const auto i = static_cast<size_t>(a);
  return i < kNames.size() ? kNames[i] : "alone";
}

void emitDiag(std::vector<AutoMatchDiagnostic> *diags, size_t row, uint16_t src,
              AutoMatchDiagnosticKind kind, std::string msg) {
  if (diags) diags->push_back({row, src, kind, std::move(msg)});
}

[[nodiscard]] constexpr bool
isSupportedTarget(BrushType type, const AutoMatchOptions &opt) noexcept {
  if (type == BrushType::Wall || type == BrushType::WallDecoration ||
      type == BrushType::Carpet || type == BrushType::Table || type == BrushType::Ground) {
    return true;
  }
  return opt.enable_extended_brushes &&
         (type == BrushType::Door || type == BrushType::Doodad ||
          type == BrushType::Border || type == BrushType::OptionalBorder);
}

struct SourceRoleKey {
  uint8_t kind = 0; // 0=none,1=wall,2=door,3=carpet,4=table,5=ground,6=border,7=doodad
  uint8_t sub_a = 0;
  uint8_t sub_b = 0;
  uint8_t flags = 0;
  uint8_t variant = 0;
  [[nodiscard]] bool operator==(const SourceRoleKey &) const noexcept = default;
};

struct MatchOutcome {
  std::vector<ReplacementTarget> targets;
  SourceRoleKey role{};
};

[[nodiscard]] std::vector<int32_t>
computeHamiltonPercentages(std::span<const uint64_t> weights) {
  const size_t n = weights.size();
  if (n == 0) return {};
  if (n == 1) return {kChanceMax};
  uint64_t total = 0;
  for (const uint64_t w : weights) total += w;
  const bool all_zero = (total == 0u);
  const uint64_t denom = all_zero ? static_cast<uint64_t>(n) : total;
  std::vector<int32_t> pct(n, 0);
  std::vector<uint64_t> rem(n, 0u);
  std::vector<size_t> rem_idx;
  rem_idx.reserve(n);
  int32_t assigned = 0;
  for (size_t i = 0; i < n; ++i) {
    const uint64_t w = all_zero ? 1u : weights[i];
    if (w == 0u) continue;
    const uint64_t scaled = w * static_cast<uint64_t>(kChanceMax);
    pct[i] = static_cast<int32_t>(scaled / denom);
    rem[i] = scaled % denom;
    assigned += pct[i];
    if (rem[i] > 0u) rem_idx.push_back(i);
  }
  if (const int32_t leftover = kChanceMax - assigned; leftover > 0) {
    std::stable_sort(rem_idx.begin(), rem_idx.end(), [&](size_t a, size_t b) { return rem[a] > rem[b]; });
    for (size_t i = 0; i < std::min(static_cast<size_t>(leftover), rem_idx.size()); ++i) pct[rem_idx[i]] += 1;
  }
  return pct;
}

[[nodiscard]] std::vector<ReplacementTarget>
normalizeWeighted32(std::span<const std::pair<uint32_t, uint32_t>> items) {
  std::vector<std::pair<uint16_t, uint32_t>> narrowed;
  narrowed.reserve(items.size());
  for (const auto &[id, w] : items) if (id > 0u && id <= 0xFFFFu) narrowed.emplace_back(static_cast<uint16_t>(id), w);
  return BrushAutoMatcher::normalizeWeightsToPercent(narrowed);
}

[[nodiscard]] std::vector<std::pair<uint16_t, uint32_t>>
collectDoodadSingles(const DoodadBrush &doodad, bool *has_composites = nullptr) {
  std::vector<std::pair<uint16_t, uint32_t>> singles;
  if (has_composites) *has_composites = false;
  for (const auto &alt : doodad.getAlternatives()) {
    if (has_composites && !alt.getComposites().empty()) *has_composites = true;
    for (const auto &s : alt.getSingleItems()) {
      if (s.itemId > 0u && s.itemId <= 0xFFFFu) singles.emplace_back(static_cast<uint16_t>(s.itemId), s.chance);
    }
  }
  return singles;
}

template <typename Fn>
void visitWallRedirects(const WallBrush &root, Fn &&fn) {
  const BrushType expected = root.getType();
  std::vector<const WallBrush *> pending{&root};
  std::unordered_set<const WallBrush *> visited;
  while (!pending.empty()) {
    const WallBrush *cur = pending.back();
    pending.pop_back();
    if (!cur || cur->getType() != expected || !visited.insert(cur).second) continue;
    if (fn(*cur)) return;
    const auto &r = cur->getRedirectBrushes();
    for (auto it = r.rbegin(); it != r.rend(); ++it) {
      if (*it && (*it)->getType() == expected && !visited.contains(*it)) pending.push_back(*it);
    }
  }
}

[[nodiscard]] uint8_t findArchwayOrdinal(const WallBrush &wall, WallAlign align,
                                         uint16_t source_id, bool is_open,
                                         bool is_locked) {
  const auto idx = static_cast<size_t>(align);
  if (idx >= WallBrush::kWallAlignCount) return 0u;
  uint8_t ord = 0u, found = 0u;
  visitWallRedirects(wall, [&](const WallBrush &cur) {
    for (const auto &d : cur.getDoorNodes()[idx]) {
      if (d.type != DoorType::Archway || d.isOpen != is_open || d.isLocked != is_locked) continue;
      if (std::ranges::find(d.items, static_cast<uint32_t>(source_id)) != d.items.end()) {
        found = ord;
        return true;
      }
      if (ord < 255u) ++ord;
    }
    return false;
  });
  return found;
}

[[nodiscard]] uint16_t findBestDoorInWall(const WallBrush &wall, WallAlign align,
                                          DoorType type, bool want_open, bool want_locked,
                                          uint8_t archway_ordinal = 0u) {
  const auto idx = static_cast<size_t>(align);
  if (idx >= WallBrush::kWallAlignCount || type == DoorType::Undefined) return 0u;
  const uint8_t want_ord = (type == DoorType::Archway) ? archway_ordinal : 0u;
  uint16_t best_id = 0u;
  int best_rank = -1;
  bool best_exact_ord = false;
  std::array<uint8_t, 5> seen_at_rank{};
  visitWallRedirects(wall, [&](const WallBrush &cur) {
    for (const auto &door : cur.getDoorNodes()[idx]) {
      if (door.type != type) continue;
      uint16_t id = 0u;
      for (const uint32_t raw : door.items) {
        if (raw > 0u && raw <= 0xFFFFu) { id = static_cast<uint16_t>(raw); break; }
      }
      if (id == 0u) continue;
      const int rank = (door.isOpen == want_open && door.isLocked == want_locked) ? 4
                     : (door.isOpen == want_open) ? 3
                     : (door.isLocked == want_locked) ? 2 : 1;
      auto &cnt = seen_at_rank[static_cast<size_t>(rank)];
      const uint8_t cur_ord = cnt;
      if (cnt < 255u) ++cnt;
      if (rank > best_rank || (rank == best_rank && !best_exact_ord && cur_ord == want_ord)) {
        best_rank = rank;
        best_id = id;
        best_exact_ord = (cur_ord == want_ord);
        if (best_rank == 4 && best_exact_ord) return true;
      }
    }
    return false;
  });
  return best_id;
}

struct ResolvedSourceWall {
  const WallBrush *brush = nullptr;
  WallAlign align = WallAlign::Pole;
  std::optional<DoorNode> door;
  uint8_t archway_ordinal = 0u;

  [[nodiscard]] SourceRoleKey toRoleKey() const noexcept {
    if (door && door->type != DoorType::Undefined) {
      const uint8_t fl = static_cast<uint8_t>((door->isOpen ? 1u : 0u) |
                                              (door->isLocked ? 2u : 0u));
      return {2, static_cast<uint8_t>(align), static_cast<uint8_t>(door->type), fl,
              archway_ordinal};
    }
    return {1, static_cast<uint8_t>(align), 0, 0, 0};
  }
};

[[nodiscard]] std::optional<ResolvedSourceWall>
findSourceWall(uint16_t source_id, BrushType req_type, const BrushRegistry &reg) {
  std::optional<ResolvedSourceWall> fallback;
  for (const IBrush *b : reg.getRegisteredBrushesForItem(source_id)) {
    if (!b || b->getType() != req_type) continue;
    const auto *wall = static_cast<const WallBrush *>(b);
    const auto door = wall->findDoorForItem(source_id);
    const auto align = wall->getAlignmentForItem(source_id);
    if (!align && !door) continue;
    const WallAlign resolved_align = align.value_or(door->alignment);
    const uint8_t arch_ord =
        (door && door->type == DoorType::Archway)
            ? findArchwayOrdinal(*wall, resolved_align, source_id, door->isOpen, door->isLocked)
            : 0u;
    ResolvedSourceWall cand{wall, resolved_align, door, arch_ord};
    if (door && door->type != DoorType::Undefined) return cand;
    if (!fallback) fallback = cand;
  }
  return fallback;
}

struct SourceBorderInfo {
  EdgeType edge = EdgeType::None;
  bool is_optional = false;
  std::optional<bool> is_outer;

  [[nodiscard]] SourceRoleKey toRoleKey() const noexcept {
    const uint8_t pol = is_outer ? (*is_outer ? 2u : 1u) : 0u;
    return {6, static_cast<uint8_t>(edge), pol, static_cast<uint8_t>(is_optional ? 1u : 0u), 0};
  }
};

[[nodiscard]] SourceBorderInfo
resolveSourceBorderInfo(uint16_t source_id, const BrushRegistry &reg) {
  SourceBorderInfo info;
  bool seen_outer = false, seen_inner = false;
  if (const auto *meta = reg.getBorderItemMetadata(source_id)) {
    if (meta->alignment != EdgeType::None) info.edge = meta->alignment;
    info.is_optional = meta->isOptional;
  }

  auto inspectBlock = [&](const BorderBlock &blk, bool opt, std::optional<bool> outer) {
    for (size_t i = 1; i < BorderBlock::kEdgeTypeCount; ++i) {
      const auto e = static_cast<EdgeType>(i);
      for (const auto &[cid, _] : blk.getItems(e)) {
        if (cid != source_id) continue;
        if (info.edge == EdgeType::None) info.edge = e;
        if (opt) info.is_optional = true;
        if (outer) (*outer ? seen_outer : seen_inner) = true;
        return;
      }
    }
  };
  auto inspectBorder = [&](const BorderBrush &bb) -> bool {
    const auto e = bb.findEdgeForItem(source_id);
    if (!e || *e == EdgeType::None) return false;
    if (info.edge == EdgeType::None) info.edge = *e;
    if (const auto *t = reg.getBorderTemplate(bb.getBorderId()); t && t->isOptional()) {
      info.is_optional = true;
    }
    return true;
  };

  for (const IBrush *b : reg.getRegisteredBrushesForItem(source_id)) {
    if (!b) continue;
    if (b->getType() == BrushType::Ground) {
      const auto &gb = *static_cast<const GroundBrush *>(b);
      if (const auto &opt = gb.getOptionalBorder()) inspectBlock(*opt, true, std::nullopt);
      for (const auto &rule : gb.getBorderRules()) inspectBlock(rule.block, false, rule.outer);
    } else if (b->getType() == BrushType::Border) (void)inspectBorder(*static_cast<const BorderBrush *>(b));
  }
  if (info.edge == EdgeType::None) {
    for (const IBrush *b : reg.getAllBrushes())
      if (b && b->getType() == BrushType::Border && inspectBorder(*static_cast<const BorderBrush *>(b))) break;
  }
  if (seen_outer != seen_inner) info.is_outer = seen_outer;
  return info;
}

[[nodiscard]] bool isBaseGroundSource(uint16_t source_id, const BrushAutoMatchContext &ctx) {
  if (ctx.brush_registry) {
    for (const IBrush *b : ctx.brush_registry->getRegisteredBrushesForItem(source_id)) {
      if (!b || b->getType() != BrushType::Ground) continue;
      for (const auto &[id, _] : static_cast<const GroundBrush *>(b)->getGroundItems()) if (id == source_id) return true;
    }
  }
  const auto *def = ctx.item_store ? ctx.item_store->getItemTypeByServerId(source_id) : nullptr;
  return def && def->isGround();
}

[[nodiscard]] bool isDefaultBorderRule(const GroundBrush::BorderRule &r) noexcept {
  return r.targetNone || r.normalizedTargetName.empty() || r.normalizedTargetName == "all";
}

[[nodiscard]] MatchOutcome
matchWallFamily(uint16_t source_id, const WallBrush &target_wall,
                const BrushAutoMatchContext &ctx, const AutoMatchOptions &opt,
                std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) return {};
  const auto src = findSourceWall(source_id, target_wall.getType(), *ctx.brush_registry);
  if (!src) return {};

  MatchOutcome out{{}, src->toRoleKey()};
  if (src->door && src->door->type != DoorType::Undefined) {
    if (const uint16_t id = findBestDoorInWall(
            target_wall, src->align, src->door->type, src->door->isOpen,
            src->door->isLocked, src->archway_ordinal);
        id != 0u) {
      out.targets.push_back({id, kChanceMax});
      return out;
    }
    if (opt.strict_door_matching) {
      emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingDoorType,
               std::format("Target wall '{}' lacks {} door for item {}.",
                           target_wall.getName(), doorTypeName(src->door->type), source_id));
      return out;
    }
  }
  const auto idx = static_cast<size_t>(src->align);
  if (idx < WallBrush::kWallAlignCount) {
    visitWallRedirects(target_wall, [&](const WallBrush &cur) {
      out.targets = normalizeWeighted32(cur.getWallNodes()[idx].getItems());
      return !out.targets.empty();
    });
  }
  return out;
}

[[nodiscard]] MatchOutcome
matchGroundFamily(uint16_t source_id, const GroundBrush &target_ground,
                  const BrushAutoMatchContext &ctx,
                  std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (ctx.brush_registry) {
    const SourceBorderInfo border = resolveSourceBorderInfo(source_id, *ctx.brush_registry);
    if (border.edge != EdgeType::None) {
      MatchOutcome out{{}, border.toRoleKey()};
      auto tryBlock = [&](const BorderBlock &blk) {
        out.targets = normalizeWeighted32(blk.getItems(border.edge));
        return !out.targets.empty();
      };
      auto tryRules = [&](bool want_default, std::optional<bool> want_outer) {
        for (const auto &r : target_ground.getBorderRules()) {
          if (isDefaultBorderRule(r) != want_default) continue;
          if (want_outer && r.outer != *want_outer) continue;
          if (tryBlock(r.block)) return true;
        }
        return false;
      };
      if (border.is_optional && target_ground.getOptionalBorder() &&
          tryBlock(*target_ground.getOptionalBorder())) return out;
      if ((border.is_outer && tryRules(true, border.is_outer)) ||
          tryRules(true, std::nullopt) ||
          (border.is_outer && tryRules(false, border.is_outer)) ||
          tryRules(false, std::nullopt)) return out;
      emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
               std::format("Target ground '{}' has no '{}' border for item {}.",
                           target_ground.getName(), edgeTypeName(border.edge), source_id));
      return out;
    }
  }
  if (!isBaseGroundSource(source_id, ctx)) return {};
  return {BrushAutoMatcher::normalizeWeightsToPercent(target_ground.getGroundItems()), {5, 0, 0, 0, 0}};
}

[[nodiscard]] MatchOutcome
matchDoorFamily(uint16_t source_id, const DoorBrush &target_door,
                const BrushAutoMatchContext &ctx,
                std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) return {};
  auto src = findSourceWall(source_id, BrushType::Wall, *ctx.brush_registry);
  if (!src || !src->door || src->door->type == DoorType::Undefined) {
    src = findSourceWall(source_id, BrushType::WallDecoration, *ctx.brush_registry);
  }
  if (!src || !src->door || src->door->type == DoorType::Undefined) return {};
  MatchOutcome out{{}, src->toRoleKey()};
  const DoorType t = target_door.getDoorType();
  if (const uint16_t id = findBestDoorInWall(
          *src->brush, src->align, t, target_door.isOpen(),
          t == DoorType::Locked, src->archway_ordinal); id != 0u) {
    out.targets.push_back({id, kChanceMax});
    return out;
  }
  emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingDoorType,
           std::format("Wall '{}' lacks {} door for item {}.",
                       src->brush->getName(), doorTypeName(t), source_id));
  return out;
}

[[nodiscard]] MatchOutcome
matchDoodadFamily(uint16_t source_id, const DoodadBrush &target_doodad,
                  const BrushAutoMatchContext &ctx,
                  std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) return {};
  bool found = false, is_single = false, is_comp = false;
  for (const IBrush *b : ctx.brush_registry->getRegisteredBrushesForItem(source_id)) {
    if (!b || b->getType() != BrushType::Doodad) continue;
    found = true;
    for (const auto &alt : static_cast<const DoodadBrush *>(b)->getAlternatives()) {
      for (const auto &s : alt.getSingleItems()) is_single = is_single || (s.itemId == source_id);
      for (const auto &c : alt.getComposites())
        for (const auto &t : c.tiles)
          for (const auto &it : t.items) is_comp = is_comp || (it.itemId == source_id);
    }
  }
  if (!found) return {};
  MatchOutcome out{{}, {7, 0, 0, static_cast<uint8_t>((is_comp && !is_single) ? 1u : 0u), 0}};
  if (is_comp && !is_single) {
    emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::SkippedCompositeDoodad,
             std::format("Skipped item {}: belongs to a multi-tile composite doodad.", source_id));
    return out;
  }
  if (!is_single) return {};

  bool target_has_comp = false;
  const auto singles = collectDoodadSingles(target_doodad, &target_has_comp);
  if (singles.empty()) {
    if (target_has_comp) {
      emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::SkippedCompositeDoodad,
               std::format("Target doodad '{}' has only multi-tile composites.", target_doodad.getName()));
    }
    return out;
  }
  out.targets = BrushAutoMatcher::normalizeWeightsToPercent(singles);
  return out;
}

[[nodiscard]] MatchOutcome
matchBorderOrOptional(uint16_t source_id, const IBrush &target_brush,
                      const BrushAutoMatchContext &ctx,
                      std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  const bool is_opt = (target_brush.getType() == BrushType::OptionalBorder);
  const BrushRegistry *reg = ctx.brush_registry ? ctx.brush_registry
      : (is_opt ? static_cast<const OptionalBorderBrush &>(target_brush).getBrushRegistry() : nullptr);
  if (!reg) return {};
  const SourceBorderInfo border = resolveSourceBorderInfo(source_id, *reg);
  if (border.edge == EdgeType::None) return {};
  MatchOutcome out{{}, border.toRoleKey()};

  if (!is_opt) {
    const auto &bb = static_cast<const BorderBrush &>(target_brush);
    const auto idx = static_cast<size_t>(border.edge);
    if (idx < BorderBrush::kEdgeTypeCount) {
      out.targets = BrushAutoMatcher::normalizeWeightsToPercent(bb.getItemsByEdge()[idx]);
      if (!out.targets.empty()) return out;
    }
    emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
             std::format("Target border '{}' has no '{}' edge for item {}.",
                         bb.getName(), edgeTypeName(border.edge), source_id));
    return out;
  }

  auto tryOpt = [&](const IBrush *b) -> bool {
    if (!b) return false;
    if (b->getType() == BrushType::Ground) {
      if (const auto &opt = static_cast<const GroundBrush *>(b)->getOptionalBorder()) {
        out.targets = normalizeWeighted32(opt->getItems(border.edge));
        return !out.targets.empty();
      }
    } else if (b->getType() == BrushType::Border) {
      const auto *t = reg->getBorderTemplate(static_cast<const BorderBrush *>(b)->getBorderId());
      if (t && t->isOptional()) {
        out.targets = normalizeWeighted32(t->getItems(border.edge));
        return !out.targets.empty();
      }
    }
    return false;
  };
  for (const IBrush *b : reg->getRegisteredBrushesForItem(source_id))
    if (b && b->getType() == BrushType::Ground && tryOpt(b)) return out;
  for (const IBrush *b : reg->getAllBrushes()) if (tryOpt(b)) return out;
  emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
           std::format("No optional border template defines '{}' edge for item {}.", edgeTypeName(border.edge), source_id));
  return out;
}

template <typename BrushT, typename SlotT, typename FindSlotFn, typename TargetItemsFn, typename DiagFn>
[[nodiscard]] MatchOutcome matchAlignedSlotFamily(
    uint16_t source_id, const BrushT &target, const BrushAutoMatchContext &ctx,
    uint8_t role_kind, FindSlotFn &&find_slot, TargetItemsFn &&target_items, DiagFn &&on_missing) {
  if (!ctx.brush_registry) return {};
  std::optional<SlotT> first_slot;
  for (const IBrush *b : ctx.brush_registry->getRegisteredBrushesForItem(source_id)) {
    if (!b || b->getType() != BrushT::kStaticType) continue;
    const auto slot = find_slot(*static_cast<const BrushT *>(b));
    if (!slot) continue;
    if (!first_slot) first_slot = *slot;
    auto targets = BrushAutoMatcher::normalizeWeightsToPercent(target_items(target, *slot));
    if (!targets.empty()) return {std::move(targets), {role_kind, static_cast<uint8_t>(*slot), 0, 0, 0}};
  }
  if (first_slot) {
    on_missing(*first_slot);
    return {{}, {role_kind, static_cast<uint8_t>(*first_slot), 0, 0, 0}};
  }
  return {};
}

[[nodiscard]] MatchOutcome
matchItemInternal(uint16_t source_id, const IBrush &target_brush,
                  const BrushAutoMatchContext &ctx, const AutoMatchOptions &opt,
                  std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (source_id == 0u) return {};
  const BrushType type = target_brush.getType();
  if (!isSupportedTarget(type, opt)) {
    emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::UnsupportedBrushType,
             std::format("Brush '{}' is not supported for auto-matching.", target_brush.getName()));
    return {};
  }
  switch (type) {
  case BrushType::Wall:
  case BrushType::WallDecoration:
    return matchWallFamily(source_id, static_cast<const WallBrush &>(target_brush), ctx, opt, diags, row);
  case BrushType::Carpet:
    return matchAlignedSlotFamily<CarpetBrush, EdgeType>(
        source_id, static_cast<const CarpetBrush &>(target_brush), ctx, 3,
        [source_id](const CarpetBrush &b) -> std::optional<EdgeType> {
          const auto e = b.findEdgeForItem(source_id);
          return (e && *e != EdgeType::None) ? e : std::nullopt;
        },
        [](const CarpetBrush &b, EdgeType e) { return b.getItemsForEdge(e); },
        [&](EdgeType e) {
          emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
                   std::format("Target carpet '{}' has no '{}' edge for item {}.",
                               target_brush.getName(), edgeTypeName(e), source_id));
        });
  case BrushType::Table:
    return matchAlignedSlotFamily<TableBrush, TableAlign>(
        source_id, static_cast<const TableBrush &>(target_brush), ctx, 4,
        [source_id](const TableBrush &b) { return b.findAlignForItem(source_id); },
        [](const TableBrush &b, TableAlign a) { return b.getItemsForAlign(a); },
        [&](TableAlign a) {
          emitDiag(diags, row, source_id, AutoMatchDiagnosticKind::NoCompatibleMatch,
                   std::format("Target table '{}' has no '{}' alignment for item {}.",
                               target_brush.getName(), tableAlignName(a), source_id));
        });
  case BrushType::Ground:
    return matchGroundFamily(source_id, static_cast<const GroundBrush &>(target_brush), ctx, diags, row);
  case BrushType::Door:
    return matchDoorFamily(source_id, static_cast<const DoorBrush &>(target_brush), ctx, diags, row);
  case BrushType::Doodad:
    return matchDoodadFamily(source_id, static_cast<const DoodadBrush &>(target_brush), ctx, diags, row);
  case BrushType::Border:
  case BrushType::OptionalBorder:
    return matchBorderOrOptional(source_id, target_brush, ctx, diags, row);
  default:
    return {};
  }
}

template <typename IdT>
[[nodiscard]] std::optional<std::vector<int32_t>> tryExtractBucketWeights(
    std::span<const uint16_t> target_ids,
    std::span<const std::pair<IdT, uint32_t>> bucket) {
  if (target_ids.empty() || bucket.empty()) return std::nullopt;
  std::unordered_map<uint16_t, uint64_t> by_id;
  by_id.reserve(bucket.size());
  for (const auto &[raw_id, w] : bucket) {
    const uint32_t wide_id = static_cast<uint32_t>(raw_id);
    if (wide_id > 0u && wide_id <= 0xFFFFu) by_id[static_cast<uint16_t>(wide_id)] += w;
  }
  std::vector<uint64_t> matched;
  matched.reserve(target_ids.size());
  for (const uint16_t id : target_ids) {
    const auto it = by_id.find(id);
    if (it == by_id.end()) return std::nullopt;
    matched.push_back(it->second);
  }
  return computeHamiltonPercentages(matched);
}

[[nodiscard]] std::optional<std::vector<int32_t>>
tryExtractFromBrush(std::span<const uint16_t> target_ids, const IBrush &brush) {
  auto tryBlock = [&](const BorderBlock &blk) -> std::optional<std::vector<int32_t>> {
    for (size_t e = 1; e < BorderBlock::kEdgeTypeCount; ++e) {
      if (auto r = tryExtractBucketWeights(target_ids, std::span(blk.getItems(static_cast<EdgeType>(e))))) return r;
    }
    return std::nullopt;
  };
  auto tryArr = [&](const auto &arr, size_t start) -> std::optional<std::vector<int32_t>> {
    for (size_t i = start; i < arr.size(); ++i) {
      if (auto r = tryExtractBucketWeights(target_ids, std::span(arr[i]))) return r;
    }
    return std::nullopt;
  };
  switch (brush.getType()) {
  case BrushType::Ground: {
    const auto &gb = static_cast<const GroundBrush &>(brush);
    if (auto r = tryExtractBucketWeights(target_ids, std::span(gb.getGroundItems()))) return r;
    for (const auto &rule : gb.getBorderRules()) if (auto r = tryBlock(rule.block)) return r;
    return gb.getOptionalBorder() ? tryBlock(*gb.getOptionalBorder()) : std::nullopt;
  }
  case BrushType::Wall:
  case BrushType::WallDecoration:
    for (const auto &n : static_cast<const WallBrush &>(brush).getWallNodes())
      if (auto r = tryExtractBucketWeights(target_ids, std::span(n.getItems()))) return r;
    return std::nullopt;
  case BrushType::Carpet: return tryArr(static_cast<const CarpetBrush &>(brush).getItemsByEdge(), 1);
  case BrushType::Table: return tryArr(static_cast<const TableBrush &>(brush).getItemsByAlign(), 0);
  case BrushType::Border: return tryArr(static_cast<const BorderBrush &>(brush).getItemsByEdge(), 1);
  case BrushType::Doodad: {
    const auto singles = collectDoodadSingles(static_cast<const DoodadBrush &>(brush));
    return tryExtractBucketWeights(target_ids, std::span(singles));
  }
  default: return std::nullopt;
  }
}

} // namespace

std::vector<ReplacementTarget> BrushAutoMatcher::normalizeWeightsToPercent(
    std::span<const std::pair<uint16_t, uint32_t>> weighted_items) {
  std::vector<uint16_t> unique_ids;
  std::vector<uint64_t> summed;
  std::unordered_map<uint16_t, size_t> index_by_id;
  unique_ids.reserve(weighted_items.size());
  summed.reserve(weighted_items.size());
  index_by_id.reserve(weighted_items.size());

  for (const auto &[id, w] : weighted_items) {
    if (id == 0u) continue;
    const auto [it, ins] = index_by_id.try_emplace(id, unique_ids.size());
    if (ins) { unique_ids.push_back(id); summed.push_back(w); }
    else summed[it->second] += w;
  }
  if (unique_ids.empty()) return {};
  const auto pct = computeHamiltonPercentages(summed);
  std::vector<ReplacementTarget> targets;
  targets.reserve(unique_ids.size());
  for (size_t i = 0; i < unique_ids.size(); ++i) if (pct[i] > 0) targets.push_back({unique_ids[i], pct[i]});
  return targets;
}

std::vector<ReplacementTarget> BrushAutoMatcher::matchItemToBrush(
    uint16_t source_id, const IBrush &target_brush, const BrushAutoMatchContext &ctx,
    const AutoMatchOptions &options, std::vector<AutoMatchDiagnostic> *diagnostics, size_t row_index) {
  return matchItemInternal(source_id, target_brush, ctx, options, diagnostics, row_index).targets;
}

AutoMatchReport BrushAutoMatcher::autoMatchUnmatchedRules(
    RuleModel &model, const IBrush &target_brush,
    const BrushAutoMatchContext &ctx, const AutoMatchOptions &options) {
  AutoMatchReport report;
  const size_t rule_count = model.getRuleCount();
  if (!isSupportedTarget(target_brush.getType(), options)) {
    for (size_t row = 0; row < rule_count; ++row) {
      const auto *r = model.getRule(row);
      if (r && !r->remove && r->targets.empty() && !r->sources.empty()) {
        ++report.unmatched_rules_considered;
        ++report.skipped_incompatible;
      }
    }
    emitDiag(&report.diagnostics, 0u, 0u, AutoMatchDiagnosticKind::UnsupportedBrushType,
             std::format("Brush '{}' is not supported for auto-matching.", target_brush.getName()));
    return report;
  }

  std::vector<std::pair<size_t, std::vector<ReplacementTarget>>> pending;
  for (size_t row = 0; row < rule_count; ++row) {
    const auto *rule = model.getRule(row);
    if (!rule || rule->remove || !rule->targets.empty() || rule->sources.empty()) continue;
    ++report.unmatched_rules_considered;
    const uint16_t primary_id = rule->sources.front();
    auto primary = matchItemInternal(primary_id, target_brush, ctx, options, &report.diagnostics, row);

    for (size_t s = 1; s < rule->sources.size(); ++s) {
      const uint16_t other_id = rule->sources[s];
      const auto other = matchItemInternal(other_id, target_brush, ctx, options, nullptr, row);
      if (other.role != primary.role || other.targets != primary.targets) {
        emitDiag(&report.diagnostics, row, other_id, AutoMatchDiagnosticKind::MixedSourceRoles,
                 std::format("Rule {} mixes source roles (item {} differs from primary item {}); matched using primary source.",
                             row + 1u, other_id, primary_id));
        break;
      }
    }
    if (primary.targets.empty()) ++report.skipped_incompatible;
    else pending.emplace_back(row, std::move(primary.targets));
  }

  if (pending.empty()) return report;
  model.pushUndoSnapshot();
  for (auto &[row, targets] : pending) {
    if (auto *rule = model.getRuleMut(row)) {
      rule->targets = std::move(targets);
      rule->action = RuleAction::Replace;
      ++report.matched_rules;
    }
  }
  model.markMutated();
  return report;
}

std::optional<std::vector<int32_t>> BrushAutoMatcher::extractBrushWeightsForTargets(
    std::span<const uint16_t> target_ids, const BrushAutoMatchContext &ctx) {
  if (target_ids.empty() || !ctx.brush_registry) return std::nullopt;
  if (std::ranges::any_of(target_ids, [](uint16_t id) { return id == 0u; })) return std::nullopt;
  const uint16_t first_id = target_ids.front();
  std::unordered_set<const IBrush *> checked;
  auto tryBrush = [&](const IBrush *b) -> std::optional<std::vector<int32_t>> {
    return (b && checked.insert(b).second) ? tryExtractFromBrush(target_ids, *b) : std::nullopt;
  };
  for (const IBrush *b : ctx.brush_registry->getRegisteredBrushesForItem(first_id)) {
    if (auto w = tryBrush(b)) return w;
  }
  if (const auto *meta = ctx.brush_registry->getBorderItemMetadata(first_id);
      meta && meta->primaryTemplateId != 0u) {
    if (auto w = tryBrush(ctx.brush_registry->getBorderBrush(meta->primaryTemplateId))) return w;
  }
  for (const IBrush *b : ctx.brush_registry->getAllBrushes()) {
    if (b && b->getType() == BrushType::Border) { if (auto w = tryBrush(b)) return w; }
  }
  return std::nullopt;
}

} // namespace MapEditor::Services::Replace
