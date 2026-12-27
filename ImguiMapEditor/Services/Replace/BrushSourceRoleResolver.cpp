#include "Services/Replace/BrushSourceRoleResolver.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <unordered_set>
#include <vector>

namespace MapEditor::Services::Replace {

using namespace Brushes;

SourceRoleKey ResolvedSourceWall::toRoleKey() const noexcept {
  if (door && door->type != DoorType::Undefined) {
    const uint8_t fl = static_cast<uint8_t>((door->isOpen ? 1u : 0u) |
                                            (door->isLocked ? 2u : 0u));
    return {2, static_cast<uint8_t>(align), static_cast<uint8_t>(door->type),
            fl, archway_ordinal};
  }
  return {1, static_cast<uint8_t>(align), 0, 0, 0};
}

SourceRoleKey SourceBorderInfo::toRoleKey() const noexcept {
  const uint8_t polarity = is_outer ? (*is_outer ? 2u : 1u) : 0u;
  return {6, static_cast<uint8_t>(edge), polarity,
          static_cast<uint8_t>(is_optional ? 1u : 0u), 0};
}

void BrushSourceRoleResolver::visitWallRedirects(
    const WallBrush &root,
    const std::function<bool(const WallBrush &)> &visitor) {
  const BrushType expected = root.getType();
  std::vector<const WallBrush *> pending{&root};
  std::unordered_set<const WallBrush *> visited;
  while (!pending.empty()) {
    const WallBrush *cur = pending.back();
    pending.pop_back();
    if (!cur || cur->getType() != expected || !visited.insert(cur).second) {
      continue;
    }
    if (visitor(*cur)) {
      return;
    }
    const auto &redirects = cur->getRedirectBrushes();
    for (auto it = redirects.rbegin(); it != redirects.rend(); ++it) {
      if (*it && (*it)->getType() == expected && !visited.contains(*it)) {
        pending.push_back(*it);
      }
    }
  }
}

uint8_t BrushSourceRoleResolver::findArchwayOrdinal(const WallBrush &wall,
                                                    WallAlign align,
                                                    uint16_t source_id,
                                                    bool is_open,
                                                    bool is_locked) {
  const auto idx = static_cast<size_t>(align);
  if (idx >= WallBrush::kWallAlignCount) {
    return 0u;
  }
  uint8_t ordinal = 0u;
  uint8_t found = 0u;
  visitWallRedirects(wall, [&](const WallBrush &cur) {
    for (const auto &door : cur.getDoorNodes()[idx]) {
      if (door.type != DoorType::Archway || door.isOpen != is_open ||
          door.isLocked != is_locked) {
        continue;
      }
      if (std::ranges::find(door.items, static_cast<uint32_t>(source_id)) !=
          door.items.end()) {
        found = ordinal;
        return true;
      }
      if (ordinal < 255u) {
        ++ordinal;
      }
    }
    return false;
  });
  return found;
}

uint16_t BrushSourceRoleResolver::findBestDoorInWall(const WallBrush &wall,
                                                     WallAlign align,
                                                     DoorType type,
                                                     bool want_open,
                                                     bool want_locked,
                                                     uint8_t archway_ordinal) {
  const auto idx = static_cast<size_t>(align);
  if (idx >= WallBrush::kWallAlignCount || type == DoorType::Undefined) {
    return 0u;
  }
  const uint8_t want_ord = (type == DoorType::Archway) ? archway_ordinal : 0u;
  uint16_t best_id = 0u;
  int best_rank = -1;
  bool best_exact_ord = false;
  std::array<uint8_t, 5> seen_at_rank{};

  visitWallRedirects(wall, [&](const WallBrush &cur) {
    for (const auto &door : cur.getDoorNodes()[idx]) {
      if (door.type != type) {
        continue;
      }
      uint16_t id = 0u;
      for (const uint32_t raw : door.items) {
        if (raw > 0u && raw <= 0xFFFFu) {
          id = static_cast<uint16_t>(raw);
          break;
        }
      }
      if (id == 0u) {
        continue;
      }
      const int rank =
          (door.isOpen == want_open && door.isLocked == want_locked) ? 4
          : (door.isOpen == want_open)                               ? 3
          : (door.isLocked == want_locked)                           ? 2
                                                                     : 1;
      auto &count = seen_at_rank[static_cast<size_t>(rank)];
      const uint8_t cur_ord = count;
      if (count < 255u) {
        ++count;
      }
      if (rank > best_rank ||
          (rank == best_rank && !best_exact_ord && cur_ord == want_ord)) {
        best_rank = rank;
        best_id = id;
        best_exact_ord = (cur_ord == want_ord);
        if (best_rank == 4 && best_exact_ord) {
          return true;
        }
      }
    }
    return false;
  });
  return best_id;
}

std::optional<ResolvedSourceWall>
BrushSourceRoleResolver::findSourceWall(uint16_t source_id,
                                        BrushType required_type,
                                        const BrushRegistry &registry) {
  std::optional<ResolvedSourceWall> fallback;
  for (const IBrush *brush : registry.getRegisteredBrushesForItem(source_id)) {
    const auto *wall = asBrush<WallBrush>(brush);
    if (!wall || wall->getType() != required_type) {
      continue;
    }
    const auto door = wall->findDoorForItem(source_id);
    const auto align = wall->getAlignmentForItem(source_id);
    if (!align && !door) {
      continue;
    }
    const WallAlign resolved_align = align.value_or(door->alignment);
    const uint8_t arch_ord =
        (door && door->type == DoorType::Archway)
            ? findArchwayOrdinal(*wall, resolved_align, source_id, door->isOpen,
                                 door->isLocked)
            : 0u;
    ResolvedSourceWall candidate{wall, resolved_align, door, arch_ord};
    if (door && door->type != DoorType::Undefined) {
      return candidate;
    }
    if (!fallback) {
      fallback = candidate;
    }
  }
  return fallback;
}

SourceBorderInfo
BrushSourceRoleResolver::resolveSourceBorderInfo(uint16_t source_id,
                                                 const BrushRegistry &registry) {
  SourceBorderInfo info;
  bool seen_outer = false;
  bool seen_inner = false;
  if (const auto *meta = registry.getBorderItemMetadata(source_id)) {
    if (meta->alignment != EdgeType::None) {
      info.edge = meta->alignment;
    }
    info.is_optional = meta->isOptional;
  }

  auto inspectBlock = [&](const BorderBlock &block, bool is_opt,
                          std::optional<bool> outer) {
    for (size_t i = 1u; i < BorderBlock::kEdgeTypeCount; ++i) {
      const auto edge = static_cast<EdgeType>(i);
      for (const auto &[cid, _] : block.getItems(edge)) {
        if (cid != source_id) {
          continue;
        }
        if (info.edge == EdgeType::None) {
          info.edge = edge;
        }
        if (is_opt) {
          info.is_optional = true;
        }
        if (outer) {
          (*outer ? seen_outer : seen_inner) = true;
        }
        return;
      }
    }
  };

  auto inspectBorder = [&](const BorderBrush &border) -> bool {
    const auto edge = border.findEdgeForItem(source_id);
    if (!edge || *edge == EdgeType::None) {
      return false;
    }
    if (info.edge == EdgeType::None) {
      info.edge = *edge;
    }
    if (const auto *tmpl = registry.getBorderTemplate(border.getBorderId());
        tmpl && tmpl->isOptional()) {
      info.is_optional = true;
    }
    return true;
  };

  for (const IBrush *brush : registry.getRegisteredBrushesForItem(source_id)) {
    if (const auto *ground = asBrush<GroundBrush>(brush)) {
      if (const auto &opt = ground->getOptionalBorder()) {
        inspectBlock(*opt, true, std::nullopt);
      }
      for (const auto &rule : ground->getBorderRules()) {
        inspectBlock(rule.block, false, rule.outer);
      }
    } else if (const auto *border = asBrush<BorderBrush>(brush)) {
      (void)inspectBorder(*border);
    }
  }

  if (info.edge == EdgeType::None) {
    for (const IBrush *brush : registry.getAllBrushes()) {
      if (const auto *border = asBrush<BorderBrush>(brush);
          border && inspectBorder(*border)) {
        break;
      }
    }
  }

  if (seen_outer != seen_inner) {
    info.is_outer = seen_outer;
  }
  return info;
}

bool BrushSourceRoleResolver::isBaseGroundSource(
    uint16_t source_id, const BrushRegistry *brush_registry,
    const Domain::ItemDefinitionStore *item_store) {
  if (brush_registry) {
    for (const IBrush *brush :
         brush_registry->getRegisteredBrushesForItem(source_id)) {
      const auto *ground = asBrush<GroundBrush>(brush);
      if (!ground) {
        continue;
      }
      for (const auto &[id, _] : ground->getGroundItems()) {
        if (id == source_id) {
          return true;
        }
      }
    }
  }
  const auto *def =
      item_store ? item_store->getItemTypeByServerId(source_id) : nullptr;
  return def && def->isGround();
}

} // namespace MapEditor::Services::Replace
