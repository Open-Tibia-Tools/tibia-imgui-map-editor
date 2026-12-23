#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Enums/BrushEnums.h"
#include "BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "GroundBorderEnhancements.h"
#include "OptionalBorderBrush.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Brushes/BorderLookupService.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <ranges>
#include <tuple>

namespace MapEditor::Brushes {

namespace {

constexpr int kForceOnTopZOrder = 1000000;
constexpr int kForceUnderneathZOrder = std::numeric_limits<int>::min() + 1;

struct NeighborOffset {
  int dx;
  int dy;
  TileNeighbor bit;
};

struct NeighborState {
  bool visited = false;
  const GroundBrush *brush = nullptr;
  bool blocksBorder = false;
};

struct ResolvedBorderRule {
  const BorderBlock *block = nullptr;
  const GroundBrush *ownerBrush = nullptr;
  int zOrder = 0;
};

constexpr std::array<NeighborOffset, 8> kNeighborOffsets{{
    {-1, -1, TileNeighbor::Northwest},
    {0, -1, TileNeighbor::North},
    {1, -1, TileNeighbor::Northeast},
    {-1, 0, TileNeighbor::West},
    {1, 0, TileNeighbor::East},
    {-1, 1, TileNeighbor::Southwest},
    {0, 1, TileNeighbor::South},
    {1, 1, TileNeighbor::Southeast},
}};

bool hasBorderRule(const GroundBrush *brush, bool outerRule) {
  return brush &&
         std::ranges::any_of(brush->getBorderRules(),
                             [outerRule](const GroundBrush::BorderRule &r) {
                               return r.outer == outerRule;
                             });
}

bool hasZilchBorderRule(const GroundBrush *brush, bool outerRule) {
  return brush &&
         std::ranges::any_of(brush->getBorderRules(),
                             [outerRule](const GroundBrush::BorderRule &r) {
                               return r.outer == outerRule && r.targetNone;
                             });
}

const GroundBrush::BorderRule *findRule(const GroundBrush *brush,
                                        bool outerRule,
                                        const GroundBrush *other) {
  if (!brush) {
    return nullptr;
  }
  for (const auto &rule : brush->getBorderRules()) {
    if (rule.outer != outerRule) {
      continue;
    }
    if (!other) {
      if (rule.targetNone) {
        return &rule;
      }
      continue;
    }
    if (rule.targetNone) {
      continue;
    }
    const auto &targetName = rule.normalizedTargetName;
    if (targetName.empty() || targetName == other->getNormalizedName() ||
        targetName == "all") {
      return &rule;
    }
  }
  return nullptr;
}

int effectiveZOrder(
    const GroundBrush *brush,
    const Services::Autoborder::AutoborderExperimentalConfig *expCfg,
    const DrawContext *ctx) noexcept {
  if (!brush) {
    return 0;
  }
  if (expCfg && ctx && ctx->activeStrokeBrush == brush) {
    using Mode = Services::Autoborder::ZOrderOverrideMode;
    if (expCfg->z_order_mode == Mode::ForceActiveBrushOnTop) {
      return kForceOnTopZOrder;
    }
    if (expCfg->z_order_mode == Mode::ForceActiveBrushUnderneath) {
      return kForceUnderneathZOrder;
    }
  }
  return brush->getZOrder();
}

bool neighborBeatsCenterZ(
    const GroundBrush *centerBrush, const GroundBrush *neighborBrush,
    const Services::Autoborder::AutoborderExperimentalConfig *expCfg,
    const DrawContext *ctx) noexcept {
  return effectiveZOrder(centerBrush, expCfg, ctx) <
         effectiveZOrder(neighborBrush, expCfg, ctx);
}

std::optional<ResolvedBorderRule> resolveRuleTo(
    const GroundBrush *centerBrush, const GroundBrush *neighborBrush,
    const Services::Autoborder::AutoborderExperimentalConfig *expCfg,
    const DrawContext *ctx) {
  if (!centerBrush) {
    if (neighborBrush && hasZilchBorderRule(neighborBrush, true)) {
      if (const auto *rule = findRule(neighborBrush, true, nullptr)) {
        return ResolvedBorderRule{&rule->block, neighborBrush,
                                  effectiveZOrder(neighborBrush, expCfg, ctx)};
      }
    }
    return std::nullopt;
  }
  if (!neighborBrush) {
    if (!hasZilchBorderRule(centerBrush, false)) {
      return std::nullopt;
    }
    if (const auto *rule = findRule(centerBrush, false, nullptr)) {
      return ResolvedBorderRule{&rule->block, centerBrush, kVoidInnerZOrder};
    }
    return std::nullopt;
  }
  const int neighborEffZ = effectiveZOrder(neighborBrush, expCfg, ctx);
  if (neighborBeatsCenterZ(centerBrush, neighborBrush, expCfg, ctx) &&
      hasBorderRule(neighborBrush, true)) {
    if (const auto *inner = findRule(centerBrush, false, neighborBrush)) {
      return ResolvedBorderRule{&inner->block, centerBrush, neighborEffZ};
    }
    if (const auto *outer = findRule(neighborBrush, true, centerBrush)) {
      return ResolvedBorderRule{&outer->block, neighborBrush, neighborEffZ};
    }
    return std::nullopt;
  }
  if (const auto *inner = findRule(centerBrush, false, neighborBrush)) {
    return ResolvedBorderRule{&inner->block, centerBrush, neighborEffZ};
  }
  return std::nullopt;
}

void appendCluster(std::vector<GroundBorderCluster> &clusters,
                   TileNeighbor alignment, int zOrder, const BorderBlock *block,
                   const GroundBrush *ownerBrush) {
  if (alignment == TileNeighbor::None || !block) {
    return;
  }

  const uint32_t templateId = block->getTemplateId();
  if (auto it = std::ranges::find_if(
          clusters,
          [block, templateId](const GroundBorderCluster &cluster) {
            return (templateId != 0 && cluster.block &&
                    cluster.block->getTemplateId() == templateId) ||
                   cluster.block == block;
          });
      it != clusters.end()) {
    it->alignment |= alignment;
    const bool hasSource = std::ranges::any_of(
        it->sourceBlocks, [block, ownerBrush](const GroundBorderClusterSource &src) {
          return src.block == block && src.ownerBrush == ownerBrush;
        });
    if (!hasSource) {
      it->sourceBlocks.push_back({block, ownerBrush});
    }
    // Symmetric void-merge: preserve non-void zOrder, block, and ownerBrush together.
    if (it->zOrder == kVoidInnerZOrder && zOrder != kVoidInnerZOrder) {
      it->zOrder = zOrder;
      it->block = block;
      if (ownerBrush) {
        it->ownerBrush = ownerBrush;
      }
    } else if (zOrder != kVoidInnerZOrder && zOrder > it->zOrder) {
      it->zOrder = zOrder;
      it->block = block;
      if (ownerBrush) {
        it->ownerBrush = ownerBrush;
      }
    }
    return;
  }

  GroundBorderCluster cluster;
  cluster.alignment = alignment;
  cluster.zOrder = zOrder;
  cluster.block = block;
  cluster.ownerBrush = ownerBrush;
  cluster.sourceBlocks.push_back({block, ownerBrush});
  clusters.push_back(std::move(cluster));
}

void setItemIdPreservingOwner(const BrushRegistry &registry, Domain::Tile &tile,
                              Domain::Item *item, uint16_t itemId) {
  if (!item || itemId == 0) {
    return;
  }
  item->setServerId(itemId);
  if (const auto *cd = registry.getClientDataService()) {
    if (const auto *t = cd->getItemTypeByServerId(itemId)) {
      item->setType(t);
      item->setClientId(t->client_id);
    }
  }
  tile.markDirty();
}

} // namespace

void GroundBrush::updateBorderItems(Domain::ChunkedMap &map, Domain::Tile &tile,
                                    std::mt19937 *rng,
                                    const DrawContext *ctx) const {
  const auto *expCfg = ctx ? ctx->experimentalConfig : nullptr;
  const auto pos = tile.getPosition();
  const auto *borderBrush = GroundBrush::resolveGroundBrush(registry_, tile);
  const bool unbrushedGround = tile.hasGround() && !borderBrush;

  // Clean stale borders before unbrushedGround early return.
  tile.removeItemsIf([this](const Domain::Item *item) {
    return item && registry_.isRegisteredBorderItem(
                       static_cast<uint16_t>(item->getServerId()));
  });

  if (!tile.hasOptionalBorder() && ctx && ctx->autoApplyOptionalBorder &&
      tile.hasGround() &&
      (!borderBrush || !borderBrush->hasOptionalBorderRule()) &&
      OptionalBorderBrush::canApplyToTile(registry_, map, pos, false)) {
    tile.setOptionalBorder(true);
    tile.markDirty();
  }

  if (unbrushedGround && !tile.hasOptionalBorder()) {
    return;
  }

  if (auto *ground = tile.getGround(); ground && !ground->isInvalidOtbmItem()) {
    if (const uint16_t baseId = resolveBorderBaseGroundId(registry_, ground);
        baseId != 0) {
      setItemIdPreservingOwner(registry_, tile, ground, baseId);
    }
  }

  std::array<NeighborState, kNeighborOffsets.size()> neighbors{};
  for (size_t i = 0; i < kNeighborOffsets.size(); ++i) {
    const auto &off = kNeighborOffsets[i];
    const auto *neighborTile = map.getTile(pos.x + off.dx, pos.y + off.dy, pos.z);
    if (!neighborTile) {
      continue;
    }
    neighbors[i].brush = GroundBrush::resolveGroundBrush(registry_, *neighborTile);
    neighbors[i].blocksBorder =
        neighborTile->hasGround() && !neighbors[i].brush;
  }

  std::vector<GroundBorderCluster> clusters;
  clusters.reserve(8);
  bool addedOptionalCluster = false;

  for (size_t i = 0; i < neighbors.size(); ++i) {
    if (neighbors[i].visited) {
      continue;
    }
    if (neighbors[i].blocksBorder) {
      neighbors[i].visited = true;
      continue;
    }

    const auto *other = neighbors[i].brush;
    TileNeighbor alignment = TileNeighbor::None;
    for (size_t j = i; j < neighbors.size(); ++j) {
      if (!neighbors[j].visited && !neighbors[j].blocksBorder &&
          neighbors[j].brush == other) {
        neighbors[j].visited = true;
        alignment |= kNeighborOffsets[j].bit;
      }
    }

    if (alignment == TileNeighbor::None || other == borderBrush) {
      continue;
    }

    if (other) {
      bool onlyOptional = false;
      const bool hostile =
          borderBrush &&
          (other->isEnemyOf(borderBrush) || borderBrush->isEnemyOf(other));
      if (borderBrush && !hostile &&
          (other->connectsTo(borderBrush) || borderBrush->connectsTo(other))) {
        if (!other->hasOptionalBorderRule()) {
          continue;
        }
        onlyOptional = true;
      }

      if (tile.hasOptionalBorder() && other->optionalBorder_) {
        appendCluster(clusters, alignment, std::numeric_limits<int>::max(),
                      &*other->optionalBorder_, other);
        addedOptionalCluster = true;
        if (other->usesSoloOptionalBorder()) {
          onlyOptional = true;
        }
      }

      if (onlyOptional || unbrushedGround) {
        continue;
      }
    } else if (unbrushedGround) {
      continue;
    }

    if (const auto resolved =
            resolveRuleTo(borderBrush, other, expCfg, ctx)) {
      appendCluster(clusters, alignment, resolved->zOrder, resolved->block,
                    resolved->ownerBrush);
    }
  }

  if (!borderBrush && !addedOptionalCluster && tile.hasOptionalBorder()) {
    tile.setOptionalBorder(false);
    tile.setOptionalBorderBrushId(InvalidBrushId);
    tile.markDirty();
  }

  using ZMode = Services::Autoborder::ZOrderOverrideMode;
  const IBrush *activeBrush =
      (expCfg && expCfg->z_order_mode == ZMode::ForceActiveBrushOnTop && ctx)
          ? ctx->activeStrokeBrush
          : nullptr;

  std::ranges::stable_sort(
      clusters, [this, activeBrush](const GroundBorderCluster &lhs,
                                    const GroundBorderCluster &rhs) {
        if (lhs.zOrder != rhs.zOrder) {
          return lhs.zOrder < rhs.zOrder;
        }
        if (activeBrush) {
          const bool lhsActive = (lhs.ownerBrush == activeBrush);
          const bool rhsActive = (rhs.ownerBrush == activeBrush);
          if (lhsActive != rhsActive) {
            return !lhsActive && rhsActive;
          }
        }
        const uint32_t lhsTpl = lhs.block ? lhs.block->getTemplateId() : 0u;
        const uint32_t rhsTpl = rhs.block ? rhs.block->getTemplateId() : 0u;
        if (lhsTpl != rhsTpl) {
          return lhsTpl < rhsTpl;
        }
        return registry_.getBrushId(lhs.ownerBrush) <
               registry_.getBrushId(rhs.ownerBrush);
      });

  applySmartBorderClusterEnhancements(clusters);

  std::vector<SpecificCaseWorkItem> specificCases;
  for (const auto &cluster : clusters) {
    for (const auto &src : cluster.sourceBlocks) {
      if (!src.block) {
        continue;
      }
      const GroundBrush *srcOwner = src.ownerBrush ? src.ownerBrush : cluster.ownerBrush;
      for (const auto &sc : src.block->getSpecificCases()) {
        if (std::ranges::none_of(specificCases, [&sc](const SpecificCaseWorkItem &w) {
              return w.specificCase == &sc;
            })) {
          specificCases.push_back({&sc, srcOwner});
        }
      }
    }
  }

  std::array<uint16_t, 32> emittedIds{};
  uint8_t emittedCount = 0;
  auto addEdgeItems = [&](const BorderBlock &block, EdgeType edge,
                          const GroundBrush *ownerBrush, bool dedupe) -> bool {
    if (!block.hasItemsFor(edge)) {
      return false;
    }
    const auto itemId = static_cast<uint16_t>(
        block.getRandomItem(edge, rng ? *rng : registry_.getRng()));
    if (itemId == 0) {
      return false;
    }
    if (dedupe &&
        std::find(emittedIds.begin(), emittedIds.begin() + emittedCount,
                  itemId) != emittedIds.begin() + emittedCount) {
      return true;
    }

    if (auto *ground = tile.getGround(); ground && !ground->isInvalidOtbmItem()) {
      const uint16_t baseId = resolveBorderBaseGroundId(registry_, itemId);
      if (baseId != 0 &&
          (ground->getServerId() == baseId ||
           resolveBorderBaseGroundId(registry_, ground) == baseId)) {
        setItemIdPreservingOwner(registry_, tile, ground, itemId);
        if (emittedCount < emittedIds.size()) emittedIds[emittedCount++] = itemId;
        return true;
      }
    }

    DrawContext borderCtx;
    borderCtx.clientData = registry_.getClientDataService();
    borderCtx.brushRegistry = &registry_;
    borderCtx.ownerBrushId = registry_.getBrushId(ownerBrush);
    tile.insertItem(0, Types::createTypedItem(borderCtx, itemId));
    if (emittedCount < emittedIds.size()) emittedIds[emittedCount++] = itemId;
    return true;
  };

  auto addEdgeWithFallback = [&](const BorderBlock &block, EdgeType edge,
                                 const GroundBrush *ownerBrush) {
    if (addEdgeItems(block, edge, ownerBrush, false)) {
      return;
    }
    static constexpr std::array<std::tuple<EdgeType, EdgeType, EdgeType>, 4>
        kFallbacks{{
            {EdgeType::DNW, EdgeType::W, EdgeType::N},
            {EdgeType::DNE, EdgeType::E, EdgeType::N},
            {EdgeType::DSW, EdgeType::S, EdgeType::W},
            {EdgeType::DSE, EdgeType::S, EdgeType::E},
        }};
    for (const auto &[diag, h1, h2] : kFallbacks) {
      if (edge == diag) {
        if (block.hasItemsFor(h1)) addEdgeItems(block, h1, ownerBrush, true);
        if (block.hasItemsFor(h2)) addEdgeItems(block, h2, ownerBrush, true);
        return;
      }
    }
  };

  const Services::Brushes::BorderLookupService borderLookupService;
  for (auto it = clusters.rbegin(); it != clusters.rend(); ++it) {
    std::array<EdgeType, 4> curvedEdges{};
    uint8_t curvedCount = 0;
    if (tryResolveCurvedNarrowEdges(*it->block, it->alignment, curvedEdges,
                                    curvedCount,
                                    registry_.getClientDataService(),
                                    it->ownerBrush, it->sourceBlocks)) {
      for (uint8_t ei = 0; ei < curvedCount; ++ei) {
        addEdgeWithFallback(*it->block, curvedEdges[ei], it->ownerBrush);
      }
      continue;
    }
    const auto packed = borderLookupService.getBorderTypes(it->alignment);
    for (const auto edge :
         Services::Brushes::BorderLookupService::unpackFast(packed)) {
      addEdgeWithFallback(*it->block, edge, it->ownerBrush);
    }
  }

  applySpecificCases(tile, specificCases);
}

} // namespace MapEditor::Brushes
