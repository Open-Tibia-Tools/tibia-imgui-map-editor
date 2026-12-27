#pragma once

#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"

#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor::Brushes {
class BrushRegistry;
class WallBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Replace {

struct SourceRoleKey {
  // 0=none, 1=wall, 2=door, 3=carpet, 4=table, 5=ground, 6=border, 7=doodad
  uint8_t kind = 0;
  uint8_t sub_a = 0;
  uint8_t sub_b = 0;
  uint8_t flags = 0;
  uint8_t variant = 0;

  [[nodiscard]] bool operator==(const SourceRoleKey &) const noexcept = default;
};

struct ResolvedSourceWall {
  const Brushes::WallBrush *brush = nullptr;
  Brushes::WallAlign align = Brushes::WallAlign::Pole;
  std::optional<Brushes::DoorNode> door;
  uint8_t archway_ordinal = 0u;

  [[nodiscard]] SourceRoleKey toRoleKey() const noexcept;
};

struct SourceBorderInfo {
  Brushes::EdgeType edge = Brushes::EdgeType::None;
  bool is_optional = false;
  std::optional<bool> is_outer;

  [[nodiscard]] SourceRoleKey toRoleKey() const noexcept;
};

/**
 * Inspects BrushRegistry and ItemDefinitionStore to determine the semantic
 * role of a source item (wall alignment, door type/open/locked/archway
 * ordinal, wall redirect chains, border edge/polarity/optional, or base
 * ground).
 */
class BrushSourceRoleResolver {
public:
  BrushSourceRoleResolver() = delete;

  static void visitWallRedirects(
      const Brushes::WallBrush &root,
      const std::function<bool(const Brushes::WallBrush &)> &visitor);

  [[nodiscard]] static uint8_t
  findArchwayOrdinal(const Brushes::WallBrush &wall, Brushes::WallAlign align,
                     uint16_t source_id, bool is_open, bool is_locked);

  [[nodiscard]] static uint16_t
  findBestDoorInWall(const Brushes::WallBrush &wall, Brushes::WallAlign align,
                     Brushes::DoorType type, bool want_open, bool want_locked,
                     uint8_t archway_ordinal = 0u);

  [[nodiscard]] static std::optional<ResolvedSourceWall>
  findSourceWall(uint16_t source_id, Brushes::BrushType required_type,
                 const Brushes::BrushRegistry &registry);

  [[nodiscard]] static SourceBorderInfo
  resolveSourceBorderInfo(uint16_t source_id,
                          const Brushes::BrushRegistry &registry);

  [[nodiscard]] static bool
  isBaseGroundSource(uint16_t source_id,
                     const Brushes::BrushRegistry *brush_registry,
                     const Domain::ItemDefinitionStore *item_store);
};

} // namespace MapEditor::Services::Replace
