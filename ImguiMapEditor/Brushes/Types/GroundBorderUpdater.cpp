#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "BrushUtils.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Services/Brushes/BorderLookupService.h"
#include "Services/ClientDataService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <limits>
#include <ranges>

namespace MapEditor::Brushes {

namespace {

struct NeighborState {
    bool visited = false;
    const GroundBrush *brush = nullptr;
    bool blocksBorder = false;
};

struct BorderCluster {
    TileNeighbor alignment = TileNeighbor::None;
    int zOrder = 0;
    const BorderBlock *block = nullptr;
    const GroundBrush *ownerBrush = nullptr;
};

struct ResolvedBorderRule {
    const BorderBlock *block = nullptr;
    const GroundBrush *ownerBrush = nullptr;
    int zOrder = 0;
};

constexpr std::array<std::tuple<int, int, TileNeighbor>, 8> kNeighborOffsets{{
    {-1, -1, TileNeighbor::Northwest},
    {0, -1, TileNeighbor::North},
    {1, -1, TileNeighbor::Northeast},
    {-1, 0, TileNeighbor::West},
    {1, 0, TileNeighbor::East},
    {-1, 1, TileNeighbor::Southwest},
    {0, 1, TileNeighbor::South},
    {1, 1, TileNeighbor::Southeast},
}};

} // namespace

void GroundBrush::updateBorderItems(Domain::ChunkedMap &map,
                                    Domain::Tile &tile,
                                    std::mt19937 *rng) const {
  const auto pos = tile.getPosition();
  const auto *borderBrush = GroundBrush::resolveGroundBrush(registry_, tile);
  const bool unbrushedGround = tile.hasGround() && !borderBrush;
  if (unbrushedGround && !tile.hasOptionalBorder()) {
    return;
  }

  const auto isBorderItemOnAnyBrush = [this](uint16_t itemId) {
    for (auto *b : registry_.getBrushesForItem(itemId)) {
      if (const auto *gb = dynamic_cast<const GroundBrush *>(b);
          gb && gb->isBorderItem(itemId)) {
        return true;
      }
    }
    return false;
  };

  const auto resolveTypeById = [this](uint16_t itemId) -> const Domain::ItemType * {
    const auto *cd = registry_.getClientDataService();
    return cd ? cd->getItemTypeByServerId(itemId) : nullptr;
  };
  const auto resolveItemType = [&](const Domain::Item *item) -> const Domain::ItemType * {
    if (!item) return nullptr;
    if (const auto *t = item->getType()) return t;
    return resolveTypeById(item->getServerId());
  };
  const auto getBorderBaseGroundId = [&](const Domain::Item *item) -> uint16_t {
    const auto *t = resolveItemType(item);
    return (t && t->isGround()) ? t->border_base_ground_id : uint16_t{0};
  };
  const auto setItemIdPreservingOwner = [&](Domain::Item *item, uint16_t itemId) {
    if (!item || itemId == 0) return;
    item->setServerId(itemId);
    if (const auto *t = resolveTypeById(itemId)) {
      item->setType(t);
      item->setClientId(t->client_id);
    }
  };
  const auto makeBorderCtx = [&](const GroundBrush *ownerBrush) {
    DrawContext borderCtx;
    borderCtx.clientData = registry_.getClientDataService();
    borderCtx.brushRegistry = &registry_;
    borderCtx.ownerBrushId = registry_.getBrushId(ownerBrush);
    return borderCtx;
  };

  tile.removeItemsIf([&](const Domain::Item *item) {
    return item && isBorderItemOnAnyBrush(static_cast<uint16_t>(item->getServerId()));
  });

  // Reset ground-equivalent border variants (e.g. 364 -> 101) before recalculating.
  if (auto *ground = tile.getGround(); ground && !ground->isInvalidOtbmItem()) {
    if (const uint16_t baseId = getBorderBaseGroundId(ground); baseId != 0) {
      setItemIdPreservingOwner(ground, baseId);
    }
  }

  const auto hasBorderRule = [](const GroundBrush *brush, bool outerRule) {
    return brush && std::ranges::any_of(brush->borderRules_, [outerRule](const BorderRule &r) { return r.outer == outerRule; });
  };
  const auto hasZilchBorderRule = [](const GroundBrush *brush, bool outerRule) {
    return brush && std::ranges::any_of(brush->borderRules_, [outerRule](const BorderRule &r) { return r.outer == outerRule && r.targetNone; });
  };
  const auto findRule = [](const GroundBrush *brush, bool outerRule,
                           const GroundBrush *other) -> const BorderRule * {
    if (!brush) return nullptr;
    const auto otherName = other ? GroundBrush::normalizeName(other->getName()) : std::string{};
    for (const auto &rule : brush->borderRules_) {
      if (rule.outer != outerRule) continue;
      if (!other) {
        if (rule.targetNone) return &rule;
        continue;
      }
      if (rule.targetNone) continue;
      const auto targetName = GroundBrush::normalizeName(rule.targetName);
      if (targetName.empty() || targetName == otherName || targetName == "all") return &rule;
    }
    return nullptr;
  };

  const auto resolveRuleTo = [&](const GroundBrush *centerBrush,
                                  const GroundBrush *neighborBrush)
      -> std::optional<ResolvedBorderRule> {
    if (!centerBrush) {
      if (neighborBrush && hasZilchBorderRule(neighborBrush, true)) {
        if (const auto *rule = findRule(neighborBrush, true, nullptr)) {
          return ResolvedBorderRule{
              .block = &rule->block,
              .ownerBrush = neighborBrush,
              .zOrder = neighborBrush->getZOrder(),
          };
        }
      }
      return std::nullopt;
    }

    if (!neighborBrush) {
      if (!hasZilchBorderRule(centerBrush, false)) {
        return std::nullopt;
      }
      if (const auto *rule = findRule(centerBrush, false, nullptr)) {
        return ResolvedBorderRule{
            .block = &rule->block,
            .ownerBrush = centerBrush,
            .zOrder = -1000,
        };
      }
      return std::nullopt;
    }

    if (centerBrush->getZOrder() < neighborBrush->getZOrder() &&
        hasBorderRule(neighborBrush, true)) {
      if (const auto *centerInnerRule =
              findRule(centerBrush, false, neighborBrush)) {
        return ResolvedBorderRule{
            .block = &centerInnerRule->block,
            .ownerBrush = centerBrush,
            .zOrder = neighborBrush->getZOrder(),
        };
      }

      if (const auto *neighborOuterRule =
              findRule(neighborBrush, true, centerBrush)) {
        return ResolvedBorderRule{
            .block = &neighborOuterRule->block,
            .ownerBrush = neighborBrush,
            .zOrder = neighborBrush->getZOrder(),
        };
      }

      return std::nullopt;
    }

    if (const auto *centerInnerRule =
            findRule(centerBrush, false, neighborBrush)) {
      return ResolvedBorderRule{
          .block = &centerInnerRule->block,
          .ownerBrush = centerBrush,
          .zOrder = neighborBrush->getZOrder(),
      };
    }

    return std::nullopt;
  };

  const auto appendCluster = [](std::vector<BorderCluster> &clusters,
                                TileNeighbor alignment, int zOrder,
                                const BorderBlock *block,
                                const GroundBrush *ownerBrush) {
    if (alignment == TileNeighbor::None || !block) {
      return;
    }

    const uint32_t templateId = block->getTemplateId();
    if (auto it = std::ranges::find_if(
            clusters,
            [block, templateId](const BorderCluster &cluster) {
              return (templateId != 0 && cluster.block &&
                      cluster.block->getTemplateId() == templateId) ||
                     cluster.block == block;
            });
        it != clusters.end()) {
      it->alignment |= alignment;
      if (it->zOrder != -1000 && zOrder != -1000) {
        it->zOrder = std::max(it->zOrder, zOrder);
      }
      return;
    }

    clusters.push_back(BorderCluster{
        .alignment = alignment,
        .zOrder = zOrder,
        .block = block,
        .ownerBrush = ownerBrush,
    });
  };

  const auto addEdgeItems = [&](const BorderBlock &block, EdgeType edge,
                                const GroundBrush *ownerBrush) {
    if (!block.hasItemsFor(edge)) return false;
    const auto itemId = static_cast<uint16_t>(
        block.getRandomItem(edge, rng ? *rng : registry_.getRng()));
    if (itemId == 0) return false;

    // Ground-equivalent border variants replace tile->ground instead of stacking.
    if (auto *ground = tile.getGround(); ground && !ground->isInvalidOtbmItem()) {
      const auto *borderType = resolveTypeById(itemId);
      const uint16_t borderBaseId =
          (borderType && borderType->isGround()) ? borderType->border_base_ground_id : uint16_t{0};
      if (borderBaseId != 0 &&
          (ground->getServerId() == borderBaseId || getBorderBaseGroundId(ground) == borderBaseId)) {
        setItemIdPreservingOwner(ground, itemId);
        return true;
      }
    }

    tile.insertItem(0, Types::createTypedItem(makeBorderCtx(ownerBrush), itemId));
    return true;
  };

  const auto addEdgeWithFallback = [&](const BorderBlock &block, EdgeType edge,
                                       const GroundBrush *ownerBrush) {
    if (addEdgeItems(block, edge, ownerBrush)) return;
    static constexpr std::array<std::tuple<EdgeType, EdgeType, EdgeType>, 4> kFallbacks{{
        {EdgeType::DNW, EdgeType::W, EdgeType::N},
        {EdgeType::DNE, EdgeType::E, EdgeType::N},
        {EdgeType::DSW, EdgeType::S, EdgeType::W},
        {EdgeType::DSE, EdgeType::S, EdgeType::E},
    }};
    for (const auto &[diag, h1, h2] : kFallbacks) {
      if (edge == diag) {
        if (block.hasItemsFor(h1)) {
          addEdgeItems(block, h1, ownerBrush);
        }
        if (block.hasItemsFor(h2)) {
          addEdgeItems(block, h2, ownerBrush);
        }
        return;
      }
    }
  };

  std::array<NeighborState, kNeighborOffsets.size()> neighbors {};
  for (size_t index = 0; index < kNeighborOffsets.size(); ++index) {
    const auto &[dx, dy, _] = kNeighborOffsets[index];
    const auto *neighborTile = map.getTile(pos.x + dx, pos.y + dy, pos.z);
    if (!neighborTile) {
      continue;
    }

    neighbors[index].brush = GroundBrush::resolveGroundBrush(registry_, *neighborTile);
    neighbors[index].blocksBorder =
        neighborTile->hasGround() && !neighbors[index].brush;
  }

  std::vector<BorderCluster> clusters;
  clusters.reserve(8);

  bool addedOptionalCluster = false;
  for (size_t index = 0; index < neighbors.size(); ++index) {
    if (neighbors[index].visited) {
      continue;
    }

    if (neighbors[index].blocksBorder) {
      neighbors[index].visited = true;
      continue;
    }

    const auto *other = neighbors[index].brush;
    TileNeighbor alignment = TileNeighbor::None;
    for (size_t probe = index; probe < neighbors.size(); ++probe) {
      if (!neighbors[probe].visited && !neighbors[probe].blocksBorder &&
          neighbors[probe].brush == other) {
        neighbors[probe].visited = true;
        alignment |= std::get<2>(kNeighborOffsets[probe]);
      }
    }

    if (alignment == TileNeighbor::None) {
      continue;
    }

    if (other == borderBrush) {
      continue;
    }

    if (other) {
      bool onlyOptionalBorder = false;
      if (borderBrush &&
          (other->connectsTo(borderBrush) || borderBrush->connectsTo(other))) {
        if (!other->hasOptionalBorderRule()) {
          continue;
        }
        onlyOptionalBorder = true;
      }

      if (tile.hasOptionalBorder() && other->optionalBorder_) {
        appendCluster(clusters, alignment, std::numeric_limits<int>::max(),
                      &*other->optionalBorder_, other);
        addedOptionalCluster = true;
        if (other->usesSoloOptionalBorder()) {
          onlyOptionalBorder = true;
        }
      }

      if (onlyOptionalBorder || unbrushedGround) {
        continue;
      }
    } else if (unbrushedGround) {
      continue;
    }

    if (const auto resolved = resolveRuleTo(borderBrush, other)) {
      appendCluster(clusters, alignment, resolved->zOrder, resolved->block,
                    resolved->ownerBrush);
    }
  }

  if (!borderBrush && !addedOptionalCluster && tile.hasOptionalBorder()) {
    tile.setOptionalBorder(false);
    tile.setOptionalBorderBrushId(InvalidBrushId);
    tile.markDirty();
  }

  std::ranges::sort(clusters, [](const BorderCluster &lhs,
                                 const BorderCluster &rhs) {
    return lhs.zOrder < rhs.zOrder;
  });

  std::vector<SpecificCaseWorkItem> specificCases;
  for (const auto &cluster : clusters) {
    if (!cluster.block) {
      continue;
    }
    for (const auto &specificCase : cluster.block->getSpecificCases()) {
      const bool alreadyQueued = std::ranges::any_of(
          specificCases, [&specificCase](const SpecificCaseWorkItem &item) {
            return item.specificCase == &specificCase;
          });
      if (!alreadyQueued) {
        specificCases.push_back(
            {.specificCase = &specificCase, .ownerBrush = cluster.ownerBrush});
      }
    }
  }

  const Services::Brushes::BorderLookupService borderLookupService;
  for (auto it = clusters.rbegin(); it != clusters.rend(); ++it) {
    const auto packed = borderLookupService.getBorderTypes(it->alignment);
    for (const auto edge : Services::Brushes::BorderLookupService::unpack(packed)) {
      addEdgeWithFallback(*it->block, edge, it->ownerBrush);
    }
  }

  applySpecificCases(tile, specificCases);
}

} // namespace MapEditor::Brushes
