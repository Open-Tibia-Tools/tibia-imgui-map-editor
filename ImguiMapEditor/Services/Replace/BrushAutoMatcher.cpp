#include "Services/Replace/BrushAutoMatcher.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Services/Replace/BrushSourceRoleResolver.h"
#include "Services/Replace/BrushWeightExtractor.h"
#include "Services/Replace/RuleModel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

using namespace Brushes;
using namespace Domain::Replace;

[[nodiscard]] constexpr std::string_view doorTypeName(DoorType type) noexcept {
  constexpr std::array<std::string_view, 9> kNames = {
      "undefined", "archway",    "normal", "locked",      "quest",
      "magic",     "normal_alt", "window", "hatch_window"};
  const auto idx = static_cast<size_t>(type);
  return idx < kNames.size() ? kNames[idx] : "undefined";
}

[[nodiscard]] constexpr std::string_view edgeTypeName(EdgeType edge) noexcept {
  constexpr std::array<std::string_view, 14> kNames = {
      "none", "n",   "e",   "s",   "w",   "cnw", "cne",
      "csw",  "cse", "dnw", "dne", "dse", "dsw", "center"};
  const auto idx = static_cast<size_t>(edge);
  return idx < kNames.size() ? kNames[idx] : "none";
}

[[nodiscard]] constexpr std::string_view
tableAlignName(TableAlign align) noexcept {
  constexpr std::array<std::string_view, 7> kNames = {
      "north", "south", "east", "west", "horizontal", "vertical", "alone"};
  const auto idx = static_cast<size_t>(align);
  return idx < kNames.size() ? kNames[idx] : "alone";
}

void emitDiagnostic(std::vector<AutoMatchDiagnostic> *diags, size_t row,
                    uint16_t source_id, AutoMatchDiagnosticKind kind,
                    std::string message) {
  if (diags) {
    diags->push_back({row, source_id, kind, std::move(message)});
  }
}

[[nodiscard]] constexpr bool
isSupportedTarget(BrushType type, const AutoMatchOptions &opt) noexcept {
  if (type == BrushType::Wall || type == BrushType::WallDecoration ||
      type == BrushType::Carpet || type == BrushType::Table ||
      type == BrushType::Ground) {
    return true;
  }
  return opt.enable_extended_brushes &&
         (type == BrushType::Door || type == BrushType::Doodad ||
          type == BrushType::Border || type == BrushType::OptionalBorder);
}

struct MatchOutcome {
  std::vector<ReplacementTarget> targets;
  SourceRoleKey role{};
};

[[nodiscard]] std::vector<ReplacementTarget>
normalizeWeighted32(std::span<const std::pair<uint32_t, uint32_t>> items) {
  std::vector<std::pair<uint16_t, uint32_t>> narrowed;
  narrowed.reserve(items.size());
  for (const auto &[id, weight] : items) {
    if (id > 0u && id <= 0xFFFFu) {
      narrowed.emplace_back(static_cast<uint16_t>(id), weight);
    }
  }
  return BrushAutoMatcher::normalizeWeightsToPercent(narrowed);
}

[[nodiscard]] bool
isDefaultBorderRule(const GroundBrush::BorderRule &rule) noexcept {
  return rule.targetNone || rule.normalizedTargetName.empty() ||
         rule.normalizedTargetName == "all";
}

[[nodiscard]] MatchOutcome
matchWallFamily(uint16_t source_id, const WallBrush &target_wall,
                const BrushAutoMatchContext &ctx, const AutoMatchOptions &opt,
                std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) {
    return {};
  }
  const auto src = BrushSourceRoleResolver::findSourceWall(
      source_id, target_wall.getType(), *ctx.brush_registry);
  if (!src) {
    return {};
  }

  MatchOutcome out{{}, src->toRoleKey()};
  if (src->door && src->door->type != DoorType::Undefined) {
    if (const uint16_t id = BrushSourceRoleResolver::findBestDoorInWall(
            target_wall, src->align, src->door->type, src->door->isOpen,
            src->door->isLocked, src->archway_ordinal);
        id != 0u) {
      out.targets.push_back({id, kChanceMax});
      return out;
    }
    if (opt.strict_door_matching) {
      emitDiagnostic(
          diags, row, source_id, AutoMatchDiagnosticKind::MissingDoorType,
          std::format("Target wall '{}' lacks {} door for item {}.",
                      target_wall.getName(), doorTypeName(src->door->type),
                      source_id));
      return out;
    }
  }

  const auto idx = static_cast<size_t>(src->align);
  if (idx < WallBrush::kWallAlignCount) {
    BrushSourceRoleResolver::visitWallRedirects(
        target_wall, [&](const WallBrush &cur) {
          out.targets =
              normalizeWeighted32(cur.getWallNodes()[idx].getItems());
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
    const SourceBorderInfo border =
        BrushSourceRoleResolver::resolveSourceBorderInfo(source_id,
                                                         *ctx.brush_registry);
    if (border.edge != EdgeType::None) {
      MatchOutcome out{{}, border.toRoleKey()};
      auto tryBlock = [&](const BorderBlock &block) {
        out.targets = normalizeWeighted32(block.getItems(border.edge));
        return !out.targets.empty();
      };
      auto tryRules = [&](bool want_default, std::optional<bool> want_outer) {
        for (const auto &rule : target_ground.getBorderRules()) {
          if (isDefaultBorderRule(rule) != want_default) {
            continue;
          }
          if (want_outer && rule.outer != *want_outer) {
            continue;
          }
          if (tryBlock(rule.block)) {
            return true;
          }
        }
        return false;
      };
      if (border.is_optional && target_ground.getOptionalBorder() &&
          tryBlock(*target_ground.getOptionalBorder())) {
        return out;
      }
      if ((border.is_outer && tryRules(true, border.is_outer)) ||
          tryRules(true, std::nullopt) ||
          (border.is_outer && tryRules(false, border.is_outer)) ||
          tryRules(false, std::nullopt)) {
        return out;
      }
      emitDiagnostic(
          diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
          std::format("Target ground '{}' has no '{}' border for item {}.",
                      target_ground.getName(), edgeTypeName(border.edge),
                      source_id));
      return out;
    }
  }

  if (!BrushSourceRoleResolver::isBaseGroundSource(
          source_id, ctx.brush_registry, ctx.item_store)) {
    return {};
  }
  return {BrushAutoMatcher::normalizeWeightsToPercent(
              target_ground.getGroundItems()),
          {5, 0, 0, 0, 0}};
}

[[nodiscard]] MatchOutcome
matchDoorFamily(uint16_t source_id, const DoorBrush &target_door,
                const BrushAutoMatchContext &ctx,
                std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) {
    return {};
  }
  auto src = BrushSourceRoleResolver::findSourceWall(source_id, BrushType::Wall,
                                                     *ctx.brush_registry);
  if (!src || !src->door || src->door->type == DoorType::Undefined) {
    src = BrushSourceRoleResolver::findSourceWall(
        source_id, BrushType::WallDecoration, *ctx.brush_registry);
  }
  if (!src || !src->door || src->door->type == DoorType::Undefined) {
    return {};
  }

  MatchOutcome out{{}, src->toRoleKey()};
  const DoorType door_type = target_door.getDoorType();
  if (const uint16_t id = BrushSourceRoleResolver::findBestDoorInWall(
          *src->brush, src->align, door_type, target_door.isOpen(),
          door_type == DoorType::Locked, src->archway_ordinal);
      id != 0u) {
    out.targets.push_back({id, kChanceMax});
    return out;
  }
  emitDiagnostic(diags, row, source_id,
                 AutoMatchDiagnosticKind::MissingDoorType,
                 std::format("Wall '{}' lacks {} door for item {}.",
                             src->brush->getName(), doorTypeName(door_type),
                             source_id));
  return out;
}

[[nodiscard]] MatchOutcome
matchDoodadFamily(uint16_t source_id, const DoodadBrush &target_doodad,
                  const BrushAutoMatchContext &ctx,
                  std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) {
    return {};
  }
  bool found = false;
  bool is_single = false;
  bool is_composite = false;
  for (const IBrush *brush :
       ctx.brush_registry->getRegisteredBrushesForItem(source_id)) {
    const auto *doodad = asBrush<DoodadBrush>(brush);
    if (!doodad) {
      continue;
    }
    found = true;
    for (const auto &alt : doodad->getAlternatives()) {
      for (const auto &single : alt.getSingleItems()) {
        is_single = is_single || (single.itemId == source_id);
      }
      for (const auto &comp : alt.getComposites()) {
        for (const auto &tile : comp.tiles) {
          for (const auto &item : tile.items) {
            is_composite = is_composite || (item.itemId == source_id);
          }
        }
      }
    }
  }
  if (!found) {
    return {};
  }

  MatchOutcome out{
      {},
      {7, 0, 0, static_cast<uint8_t>((is_composite && !is_single) ? 1u : 0u),
       0}};
  if (is_composite && !is_single) {
    emitDiagnostic(
        diags, row, source_id, AutoMatchDiagnosticKind::SkippedCompositeDoodad,
        std::format(
            "Skipped item {}: belongs to a multi-tile composite doodad.",
            source_id));
    return out;
  }
  if (!is_single) {
    return {};
  }

  bool target_has_composites = false;
  const auto singles = BrushWeightExtractor::collectDoodadSingles(
      target_doodad, &target_has_composites);
  if (singles.empty()) {
    if (target_has_composites) {
      emitDiagnostic(
          diags, row, source_id,
          AutoMatchDiagnosticKind::SkippedCompositeDoodad,
          std::format("Target doodad '{}' has only multi-tile composites.",
                      target_doodad.getName()));
    }
    return out;
  }
  out.targets = BrushAutoMatcher::normalizeWeightsToPercent(singles);
  return out;
}

[[nodiscard]] MatchOutcome
matchBorderBrush(uint16_t source_id, const BorderBrush &target_border,
                 const BrushAutoMatchContext &ctx,
                 std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  if (!ctx.brush_registry) {
    return {};
  }
  const SourceBorderInfo border =
      BrushSourceRoleResolver::resolveSourceBorderInfo(source_id,
                                                       *ctx.brush_registry);
  if (border.edge == EdgeType::None) {
    return {};
  }

  MatchOutcome out{{}, border.toRoleKey()};
  const auto idx = static_cast<size_t>(border.edge);
  if (idx < BorderBrush::kEdgeTypeCount) {
    out.targets = BrushAutoMatcher::normalizeWeightsToPercent(
        target_border.getItemsByEdge()[idx]);
    if (!out.targets.empty()) {
      return out;
    }
  }
  emitDiagnostic(diags, row, source_id,
                 AutoMatchDiagnosticKind::MissingBorderEdge,
                 std::format("Target border '{}' has no '{}' edge for item {}.",
                             target_border.getName(), edgeTypeName(border.edge),
                             source_id));
  return out;
}

[[nodiscard]] MatchOutcome
matchOptionalBorderBrush(uint16_t source_id,
                         const OptionalBorderBrush &target_optional,
                         const BrushAutoMatchContext &ctx,
                         std::vector<AutoMatchDiagnostic> *diags, size_t row) {
  const BrushRegistry *reg = ctx.brush_registry
                                 ? ctx.brush_registry
                                 : target_optional.getBrushRegistry();
  if (!reg) {
    return {};
  }
  const SourceBorderInfo border =
      BrushSourceRoleResolver::resolveSourceBorderInfo(source_id, *reg);
  if (border.edge == EdgeType::None) {
    return {};
  }

  MatchOutcome out{{}, border.toRoleKey()};
  auto tryOptional = [&](const IBrush *brush) -> bool {
    if (const auto *ground = asBrush<GroundBrush>(brush)) {
      if (const auto &opt = ground->getOptionalBorder()) {
        out.targets = normalizeWeighted32(opt->getItems(border.edge));
        return !out.targets.empty();
      }
    } else if (const auto *border_brush = asBrush<BorderBrush>(brush)) {
      const auto *tmpl = reg->getBorderTemplate(border_brush->getBorderId());
      if (tmpl && tmpl->isOptional()) {
        out.targets = normalizeWeighted32(tmpl->getItems(border.edge));
        return !out.targets.empty();
      }
    }
    return false;
  };

  for (const IBrush *brush : reg->getRegisteredBrushesForItem(source_id)) {
    if (asBrush<GroundBrush>(brush) && tryOptional(brush)) {
      return out;
    }
  }
  for (const IBrush *brush : reg->getAllBrushes()) {
    if (tryOptional(brush)) {
      return out;
    }
  }
  emitDiagnostic(
      diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
      std::format("No optional border template defines '{}' edge for item {}.",
                  edgeTypeName(border.edge), source_id));
  return out;
}

template <typename BrushT, typename SlotT, typename FindSlotFn,
          typename TargetItemsFn, typename DiagFn>
[[nodiscard]] MatchOutcome
matchAlignedSlotFamily(uint16_t source_id, const BrushT &target,
                       const BrushAutoMatchContext &ctx, uint8_t role_kind,
                       FindSlotFn &&find_slot, TargetItemsFn &&target_items,
                       DiagFn &&on_missing) {
  if (!ctx.brush_registry) {
    return {};
  }
  std::optional<SlotT> first_slot;
  for (const IBrush *brush :
       ctx.brush_registry->getRegisteredBrushesForItem(source_id)) {
    const auto *typed = asBrush<BrushT>(brush);
    if (!typed) {
      continue;
    }
    const auto slot = find_slot(*typed);
    if (!slot) {
      continue;
    }
    if (!first_slot) {
      first_slot = *slot;
    }
    auto targets = BrushAutoMatcher::normalizeWeightsToPercent(
        target_items(target, *slot));
    if (!targets.empty()) {
      return {std::move(targets),
              {role_kind, static_cast<uint8_t>(*slot), 0, 0, 0}};
    }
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
  if (source_id == 0u) {
    return {};
  }
  if (!isSupportedTarget(target_brush.getType(), opt)) {
    emitDiagnostic(
        diags, row, source_id, AutoMatchDiagnosticKind::UnsupportedBrushType,
        std::format("Brush '{}' is not supported for auto-matching.",
                    target_brush.getName()));
    return {};
  }

  if (const auto *wall = asBrush<WallBrush>(&target_brush)) {
    return matchWallFamily(source_id, *wall, ctx, opt, diags, row);
  }
  if (const auto *carpet = asBrush<CarpetBrush>(&target_brush)) {
    return matchAlignedSlotFamily<CarpetBrush, EdgeType>(
        source_id, *carpet, ctx, 3,
        [source_id](const CarpetBrush &brush) -> std::optional<EdgeType> {
          const auto edge = brush.findEdgeForItem(source_id);
          return (edge && *edge != EdgeType::None) ? edge : std::nullopt;
        },
        [](const CarpetBrush &brush, EdgeType edge) {
          return brush.getItemsForEdge(edge);
        },
        [&](EdgeType edge) {
          emitDiagnostic(
              diags, row, source_id, AutoMatchDiagnosticKind::MissingBorderEdge,
              std::format("Target carpet '{}' has no '{}' edge for item {}.",
                          carpet->getName(), edgeTypeName(edge), source_id));
        });
  }
  if (const auto *table = asBrush<TableBrush>(&target_brush)) {
    return matchAlignedSlotFamily<TableBrush, TableAlign>(
        source_id, *table, ctx, 4,
        [source_id](const TableBrush &brush) {
          return brush.findAlignForItem(source_id);
        },
        [](const TableBrush &brush, TableAlign align) {
          return brush.getItemsForAlign(align);
        },
        [&](TableAlign align) {
          emitDiagnostic(
              diags, row, source_id, AutoMatchDiagnosticKind::NoCompatibleMatch,
              std::format(
                  "Target table '{}' has no '{}' alignment for item {}.",
                  table->getName(), tableAlignName(align), source_id));
        });
  }
  if (const auto *ground = asBrush<GroundBrush>(&target_brush)) {
    return matchGroundFamily(source_id, *ground, ctx, diags, row);
  }
  if (const auto *door = asBrush<DoorBrush>(&target_brush)) {
    return matchDoorFamily(source_id, *door, ctx, diags, row);
  }
  if (const auto *doodad = asBrush<DoodadBrush>(&target_brush)) {
    return matchDoodadFamily(source_id, *doodad, ctx, diags, row);
  }
  if (const auto *border = asBrush<BorderBrush>(&target_brush)) {
    return matchBorderBrush(source_id, *border, ctx, diags, row);
  }
  if (const auto *opt_border = asBrush<OptionalBorderBrush>(&target_brush)) {
    return matchOptionalBorderBrush(source_id, *opt_border, ctx, diags, row);
  }
  return {};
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

  for (const auto &[id, weight] : weighted_items) {
    if (id == 0u) {
      continue;
    }
    const auto [it, inserted] = index_by_id.try_emplace(id, unique_ids.size());
    if (inserted) {
      unique_ids.push_back(id);
      summed.push_back(weight);
    } else {
      summed[it->second] += weight;
    }
  }
  if (unique_ids.empty()) {
    return {};
  }

  const auto pct = RuleModel::computeHamiltonPercentages(summed);
  std::vector<ReplacementTarget> targets;
  targets.reserve(unique_ids.size());
  for (size_t i = 0u; i < unique_ids.size(); ++i) {
    if (pct[i] > 0) {
      targets.push_back({unique_ids[i], pct[i]});
    }
  }
  return targets;
}

std::vector<ReplacementTarget> BrushAutoMatcher::matchItemToBrush(
    uint16_t source_id, const IBrush &target_brush,
    const BrushAutoMatchContext &ctx, const AutoMatchOptions &options,
    std::vector<AutoMatchDiagnostic> *diagnostics, size_t row_index) {
  return matchItemInternal(source_id, target_brush, ctx, options, diagnostics,
                           row_index)
      .targets;
}

AutoMatchReport BrushAutoMatcher::autoMatchUnmatchedRules(
    RuleModel &model, const IBrush &target_brush,
    const BrushAutoMatchContext &ctx, const AutoMatchOptions &options) {
  AutoMatchReport report;
  const size_t rule_count = model.getRuleCount();
  if (!isSupportedTarget(target_brush.getType(), options)) {
    for (size_t row = 0u; row < rule_count; ++row) {
      const auto *rule = model.getRule(row);
      if (rule && !rule->remove && rule->targets.empty() &&
          !rule->sources.empty()) {
        ++report.unmatched_rules_considered;
        ++report.skipped_incompatible;
      }
    }
    emitDiagnostic(
        &report.diagnostics, 0u, 0u,
        AutoMatchDiagnosticKind::UnsupportedBrushType,
        std::format("Brush '{}' is not supported for auto-matching.",
                    target_brush.getName()));
    return report;
  }

  std::vector<std::pair<size_t, std::vector<ReplacementTarget>>> pending;
  for (size_t row = 0u; row < rule_count; ++row) {
    const auto *rule = model.getRule(row);
    if (!rule || rule->remove || !rule->targets.empty() ||
        rule->sources.empty()) {
      continue;
    }
    ++report.unmatched_rules_considered;
    const uint16_t primary_id = rule->sources.front();
    auto primary = matchItemInternal(primary_id, target_brush, ctx, options,
                                     &report.diagnostics, row);

    for (size_t s = 1u; s < rule->sources.size(); ++s) {
      const uint16_t other_id = rule->sources[s];
      const auto other = matchItemInternal(other_id, target_brush, ctx, options,
                                           nullptr, row);
      if (other.role != primary.role || other.targets != primary.targets) {
        emitDiagnostic(
            &report.diagnostics, row, other_id,
            AutoMatchDiagnosticKind::MixedSourceRoles,
            std::format("Rule {} mixes source roles (item {} differs from "
                        "primary item {}); matched using primary source.",
                        row + 1u, other_id, primary_id));
        break;
      }
    }
    if (primary.targets.empty()) {
      ++report.skipped_incompatible;
    } else {
      pending.emplace_back(row, std::move(primary.targets));
    }
  }

  if (pending.empty()) {
    return report;
  }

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

std::optional<std::vector<int32_t>>
BrushAutoMatcher::extractBrushWeightsForTargets(
    std::span<const uint16_t> target_ids, const BrushAutoMatchContext &ctx) {
  return BrushWeightExtractor::extractForTargets(target_ids,
                                                 ctx.brush_registry);
}

} // namespace MapEditor::Services::Replace
