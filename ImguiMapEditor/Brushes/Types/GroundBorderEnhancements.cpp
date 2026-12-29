#include "GroundBorderEnhancements.h"

#include "Brushes/Types/GroundBrush.h"
#include "Domain/ItemType.h"
#include "Domain/IClientDataProvider.h"
#include <vector>

namespace MapEditor::Brushes {

namespace {

constexpr TileNeighbor kCardinalMask =
    TileNeighbor::North | TileNeighbor::South | TileNeighbor::East |
    TileNeighbor::West;

[[nodiscard]] bool hasBit(TileNeighbor mask, TileNeighbor bit) noexcept {
  return (mask & bit) != TileNeighbor::None;
}

[[nodiscard]] TileNeighbor clearBit(TileNeighbor mask,
                                    TileNeighbor bit) noexcept {
  return static_cast<TileNeighbor>(static_cast<uint8_t>(mask) &
                                   ~static_cast<uint8_t>(bit));
}

[[nodiscard]] int countCardinals(TileNeighbor mask) noexcept {
  int count = 0;
  if (hasBit(mask, TileNeighbor::North)) ++count;
  if (hasBit(mask, TileNeighbor::South)) ++count;
  if (hasBit(mask, TileNeighbor::East)) ++count;
  if (hasBit(mask, TileNeighbor::West)) ++count;
  return count;
}

[[nodiscard]] bool isPartialNoDiagonalBlock(const BorderBlock *block) noexcept {
  if (!block) {
    return false;
  }
  const bool hasAnyDiag = block->hasItemsFor(EdgeType::DNW) ||
                          block->hasItemsFor(EdgeType::DNE) ||
                          block->hasItemsFor(EdgeType::DSW) ||
                          block->hasItemsFor(EdgeType::DSE);
  if (hasAnyDiag) {
    return false;
  }
  int straightCount = 0;
  if (block->hasItemsFor(EdgeType::N)) ++straightCount;
  if (block->hasItemsFor(EdgeType::S)) ++straightCount;
  if (block->hasItemsFor(EdgeType::E)) ++straightCount;
  if (block->hasItemsFor(EdgeType::W)) ++straightCount;
  return straightCount > 0 && straightCount < 4;
}

[[nodiscard]] bool isSolidOrBlockingBorder(
    const Domain::IClientDataProvider *clientData,
    const GroundBrush *ownerBrush, const BorderBlock &block) noexcept {
  if (!clientData) {
    return false;
  }
  auto isBlockingId = [clientData](uint32_t itemId) noexcept {
    const auto *type = clientData->getItemTypeByServerId(itemId);
    return type != nullptr && (type->hasFlag(Domain::ItemFlag::Unpassable) ||
                               type->hasFlag(Domain::ItemFlag::BlockMissiles));
  };
  if (ownerBrush) {
    for (const auto &[groundId, chance] : ownerBrush->getGroundItems()) {
      (void)chance;
      if (isBlockingId(groundId)) {
        return true;
      }
    }
  }
  static constexpr std::array<EdgeType, 4> kDiagonalEdges{
      EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
  for (const EdgeType edge : kDiagonalEdges) {
    for (const auto &[itemId, chance] : block.getItems(edge)) {
      (void)chance;
      if (isBlockingId(itemId)) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

bool tryResolveCurvedNarrowEdges(
    const BorderBlock &block, TileNeighbor alignment,
    std::array<EdgeType, 4> &outEdges, uint8_t &outCount,
    const Domain::IClientDataProvider *clientData,
    const GroundBrush *ownerBrush,
    std::span<const GroundBorderClusterSource> extraSources) noexcept {
  if (isSolidOrBlockingBorder(clientData, ownerBrush, block)) {
    return false;
  }
  for (const auto &src : extraSources) {
    if (src.block && isSolidOrBlockingBorder(clientData, src.ownerBrush, *src.block)) {
      return false;
    }
  }
  const TileNeighbor card = alignment & kCardinalMask;
  const bool n = hasBit(card, TileNeighbor::North);
  const bool s = hasBit(card, TileNeighbor::South);
  const bool e = hasBit(card, TileNeighbor::East);
  const bool w = hasBit(card, TileNeighbor::West);

  if (!n && w && s && e) {
    if (block.hasItemsFor(EdgeType::DSW) && block.hasItemsFor(EdgeType::DSE)) {
      outEdges = {EdgeType::DSW, EdgeType::DSE, EdgeType::None, EdgeType::None};
      outCount = 2;
      return true;
    }
    return false;
  }
  if (n && !s && w && e) {
    if (block.hasItemsFor(EdgeType::DNW) && block.hasItemsFor(EdgeType::DNE)) {
      outEdges = {EdgeType::DNW, EdgeType::DNE, EdgeType::None, EdgeType::None};
      outCount = 2;
      return true;
    }
    return false;
  }
  if (n && w && s && !e) {
    if (block.hasItemsFor(EdgeType::DNW) && block.hasItemsFor(EdgeType::DSW)) {
      outEdges = {EdgeType::DNW, EdgeType::DSW, EdgeType::None, EdgeType::None};
      outCount = 2;
      return true;
    }
    return false;
  }
  if (n && e && s && !w) {
    if (block.hasItemsFor(EdgeType::DNE) && block.hasItemsFor(EdgeType::DSE)) {
      outEdges = {EdgeType::DNE, EdgeType::DSE, EdgeType::None, EdgeType::None};
      outCount = 2;
      return true;
    }
    return false;
  }
  if (n && s && e && w) {
    if (block.hasItemsFor(EdgeType::DNW) && block.hasItemsFor(EdgeType::DNE) &&
        block.hasItemsFor(EdgeType::DSW) && block.hasItemsFor(EdgeType::DSE)) {
      outEdges = {EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
      outCount = 4;
      return true;
    }
    return false;
  }
  return false;
}

void applySmartBorderClusterEnhancements(
    std::vector<GroundBorderCluster> &clusters) {
  if (clusters.empty()) {
    return;
  }

  for (auto &cluster : clusters) {
    if (!isPartialNoDiagonalBlock(cluster.block)) {
      continue;
    }
    const TileNeighbor card = cluster.alignment & kCardinalMask;
    const bool hasOpp = (hasBit(card, TileNeighbor::North) &&
                         hasBit(card, TileNeighbor::South)) ||
                        (hasBit(card, TileNeighbor::East) &&
                         hasBit(card, TileNeighbor::West));
    if (!hasOpp && countCardinals(card) < 3) {
      continue;
    }
    if (!cluster.block->hasItemsFor(EdgeType::N)) {
      cluster.alignment = clearBit(cluster.alignment, TileNeighbor::North);
    }
    if (!cluster.block->hasItemsFor(EdgeType::S)) {
      cluster.alignment = clearBit(cluster.alignment, TileNeighbor::South);
    }
    if (!cluster.block->hasItemsFor(EdgeType::E)) {
      cluster.alignment = clearBit(cluster.alignment, TileNeighbor::East);
    }
    if (!cluster.block->hasItemsFor(EdgeType::W)) {
      cluster.alignment = clearBit(cluster.alignment, TileNeighbor::West);
    }
  }

  std::erase_if(clusters, [](const GroundBorderCluster &cluster) {
    return cluster.alignment == TileNeighbor::None;
  });
}

} // namespace MapEditor::Brushes
