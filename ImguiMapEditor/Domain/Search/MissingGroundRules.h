#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Domain::Search {

/**
 * Tile role classification flags used by "Find Missing Grounds" and
 * "Show Missing Ground" rules (1:1 port of RME Redux missing_ground.h).
 *
 * Catches ungrounded tiles that hide invisible holes or blocking traps while
 * keeping exterior architectural trims (ledges, balcony brackets, cliff edges)
 * quiet.
 */
enum class MissingGroundRoleFlags : uint16_t {
  None             = 0,
  HasGround        = static_cast<uint16_t>(1u << 0),
  OpenFloor        = static_cast<uint16_t>(1u << 1),
  Barrier          = static_cast<uint16_t>(1u << 2),
  HasWall          = static_cast<uint16_t>(1u << 3),
  Functional       = static_cast<uint16_t>(1u << 4),
  HasSoftContent   = static_cast<uint16_t>(1u << 5),
  HasStaticContent = static_cast<uint16_t>(1u << 6),
  IsTrim           = static_cast<uint16_t>(1u << 7),
  IsBottomClip     = static_cast<uint16_t>(1u << 8),
};

[[nodiscard]] constexpr MissingGroundRoleFlags
operator|(MissingGroundRoleFlags a, MissingGroundRoleFlags b) noexcept {
  return static_cast<MissingGroundRoleFlags>(static_cast<uint16_t>(a) |
                                             static_cast<uint16_t>(b));
}

[[nodiscard]] constexpr MissingGroundRoleFlags
operator&(MissingGroundRoleFlags a, MissingGroundRoleFlags b) noexcept {
  return static_cast<MissingGroundRoleFlags>(static_cast<uint16_t>(a) &
                                             static_cast<uint16_t>(b));
}

[[nodiscard]] constexpr MissingGroundRoleFlags
operator~(MissingGroundRoleFlags a) noexcept {
  return static_cast<MissingGroundRoleFlags>(~static_cast<uint16_t>(a));
}

constexpr MissingGroundRoleFlags &
operator|=(MissingGroundRoleFlags &a, MissingGroundRoleFlags b) noexcept {
  a = a | b;
  return a;
}

constexpr MissingGroundRoleFlags &
operator&=(MissingGroundRoleFlags &a, MissingGroundRoleFlags b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasRole(MissingGroundRoleFlags mask,
                                     MissingGroundRoleFlags flag) noexcept {
  return (static_cast<uint16_t>(mask) & static_cast<uint16_t>(flag)) != 0u;
}

[[nodiscard]] constexpr bool
hasAllRoles(MissingGroundRoleFlags mask,
            MissingGroundRoleFlags required) noexcept {
  return (mask & required) == required;
}

/**
 * Reason why an ungrounded tile is flagged as missing ground.
 * Evaluated in strict priority order matching RME Redux.
 */
enum class MissingGroundReason : uint8_t {
  None = 0,
  Functional,
  MaskedByCarpetOrContent,
  OccludedBehindBarrier,
  InteriorWall,
  SealedPocket,
  SurroundedInterior,
};

/**
 * Neighbor role flags around a candidate tile.
 * Cardinal neighbors (n, e, s, w) and 2.5D occlusion diagonal (se) are always
 * relevant; corner diagonals (nw, ne, sw) are inspected for grounded wall
 * corners when self has HasWall.
 */
struct MissingGroundNeighbors {
  MissingGroundRoleFlags n = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags e = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags s = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags w = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags se = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags nw = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags ne = MissingGroundRoleFlags::None;
  MissingGroundRoleFlags sw = MissingGroundRoleFlags::None;
};

/**
 * Item traits evaluated to decide whether an item acts as a flat border /
 * bottom-clip ground layer rather than static tile content.
 */
struct FlatBorderCriteria {
  bool is_border = false;
  bool is_always_on_bottom = false;
  int32_t top_order = 0;
  bool is_optional_border = false;
  bool is_blocking = false;
  bool blocks_missiles = false;
};

[[nodiscard]] constexpr bool isFlatBorder(const FlatBorderCriteria &c) noexcept {
  if (c.is_blocking || c.blocks_missiles) {
    return false;
  }
  return c.is_border || (c.is_always_on_bottom && c.top_order == 1) ||
         c.is_optional_border;
}

/**
 * Pure constexpr evaluation of Missing Ground rules (1:1 RME Redux parity).
 */
[[nodiscard]] constexpr MissingGroundReason
evaluateMissingGroundWithReason(MissingGroundRoleFlags self,
                                const MissingGroundNeighbors &nb) noexcept {
  using Role = MissingGroundRoleFlags;

  if (hasRole(self, Role::HasGround)) {
    return MissingGroundReason::None;
  }

  const auto countFlag = [&](Role flag) noexcept -> int32_t {
    return static_cast<int32_t>(hasRole(nb.n, flag)) +
           static_cast<int32_t>(hasRole(nb.e, flag)) +
           static_cast<int32_t>(hasRole(nb.s, flag)) +
           static_cast<int32_t>(hasRole(nb.w, flag));
  };
  const auto isVoid = [](Role neighbor) noexcept -> int32_t {
    return static_cast<int32_t>(!hasRole(neighbor, Role::HasGround | Role::Barrier));
  };

  const int32_t open_floors = countFlag(Role::OpenFloor);
  const int32_t any_grounds = countFlag(Role::HasGround);
  const int32_t voids = isVoid(nb.n) + isVoid(nb.e) + isVoid(nb.s) + isVoid(nb.w);
  const bool opposite_open_floors =
      (hasRole(nb.n, Role::OpenFloor) && hasRole(nb.s, Role::OpenFloor)) ||
      (hasRole(nb.e, Role::OpenFloor) && hasRole(nb.w, Role::OpenFloor));
  const bool opposite_any_grounds =
      (hasRole(nb.n, Role::HasGround) && hasRole(nb.s, Role::HasGround)) ||
      (hasRole(nb.e, Role::HasGround) && hasRole(nb.w, Role::HasGround));
  const bool occluded_25d = hasRole(nb.e | nb.s | nb.se, Role::Barrier);

  const bool not_void_edge =
      (voids == 0 && (open_floors >= 1 || any_grounds >= 2)) ||
      opposite_open_floors || open_floors >= 3;

  if (hasRole(self, Role::Functional) && (not_void_edge || open_floors >= 2)) {
    return MissingGroundReason::Functional;
  }

  const bool is_unblocked_surface =
      !hasRole(self, Role::HasWall | Role::Barrier | Role::IsTrim);
  if (is_unblocked_surface &&
      ((hasRole(self, Role::HasSoftContent) &&
        (not_void_edge || open_floors >= 2)) ||
       (hasRole(self, Role::IsBottomClip) && not_void_edge))) {
    return MissingGroundReason::MaskedByCarpetOrContent;
  }

  if (occluded_25d && is_unblocked_surface &&
      (opposite_open_floors || open_floors >= 3 ||
       (voids == 0 && open_floors >= 1))) {
    return MissingGroundReason::OccludedBehindBarrier;
  }

  if (hasRole(self, Role::HasWall)) {
    if (opposite_open_floors || open_floors >= 3) {
      return MissingGroundReason::InteriorWall;
    }
    const bool horiz_seam =
        ((hasRole(nb.n, Role::OpenFloor) && hasRole(nb.s, Role::HasWall)) ||
         (hasRole(nb.s, Role::OpenFloor) && hasRole(nb.n, Role::HasWall))) &&
        hasRole(nb.e, Role::HasWall) && hasRole(nb.w, Role::HasWall);
    const bool vert_seam =
        ((hasRole(nb.e, Role::OpenFloor) && hasRole(nb.w, Role::HasWall)) ||
         (hasRole(nb.w, Role::OpenFloor) && hasRole(nb.e, Role::HasWall))) &&
        hasRole(nb.n, Role::HasWall) && hasRole(nb.s, Role::HasWall);
    if (open_floors == 1 && (horiz_seam || vert_seam)) {
      return MissingGroundReason::None;
    }
    const auto isGroundedWallCorner = [](Role wall_a, Role wall_b, Role ground_a,
                                         Role ground_b, Role diag) noexcept {
      return hasRole(wall_a, Role::Barrier) && hasRole(wall_b, Role::Barrier) &&
             hasRole(ground_a, Role::HasGround) &&
             hasRole(ground_b, Role::HasGround) &&
             hasRole(diag, Role::HasGround);
    };
    const bool grounded_corner =
        isGroundedWallCorner(nb.n, nb.w, nb.e, nb.s, nb.nw) ||
        isGroundedWallCorner(nb.n, nb.e, nb.w, nb.s, nb.ne) ||
        isGroundedWallCorner(nb.s, nb.w, nb.n, nb.e, nb.sw) ||
        isGroundedWallCorner(nb.s, nb.e, nb.n, nb.w, nb.se);
    if (any_grounds >= 3 ||
        (voids == 0 && (opposite_any_grounds || grounded_corner))) {
      return MissingGroundReason::SealedPocket;
    }
    return MissingGroundReason::None;
  }

  if (hasRole(self, Role::Barrier)) {
    const auto hasGroundedWall = [](Role neighbor) noexcept {
      return hasAllRoles(neighbor, Role::HasWall | Role::HasGround);
    };
    const bool open_floor_opposite_grounded_wall =
        (hasRole(nb.n, Role::OpenFloor) && hasGroundedWall(nb.s)) ||
        (hasRole(nb.s, Role::OpenFloor) && hasGroundedWall(nb.n)) ||
        (hasRole(nb.e, Role::OpenFloor) && hasGroundedWall(nb.w)) ||
        (hasRole(nb.w, Role::OpenFloor) && hasGroundedWall(nb.e));
    if (opposite_open_floors || open_floors >= 3 || any_grounds >= 3 ||
        open_floor_opposite_grounded_wall) {
      return MissingGroundReason::SurroundedInterior;
    }
    return MissingGroundReason::None;
  }

  if (hasRole(self, Role::IsTrim)) {
    if (voids == 0) {
      if (open_floors >= 3) {
        return MissingGroundReason::SurroundedInterior;
      }
      if (open_floors >= 2) {
        return MissingGroundReason::SealedPocket;
      }
    }
    return MissingGroundReason::None;
  }

  if (hasRole(self, Role::HasStaticContent)) {
    if (open_floors >= 3) {
      return MissingGroundReason::SurroundedInterior;
    }
    if (voids == 0 && (opposite_any_grounds || any_grounds >= 3)) {
      return MissingGroundReason::SealedPocket;
    }
  }

  return MissingGroundReason::None;
}

[[nodiscard]] constexpr MissingGroundReason evaluateMissingGroundWithReason(
    MissingGroundRoleFlags self, MissingGroundRoleFlags n,
    MissingGroundRoleFlags e, MissingGroundRoleFlags s,
    MissingGroundRoleFlags w, MissingGroundRoleFlags se,
    MissingGroundRoleFlags nw = MissingGroundRoleFlags::None,
    MissingGroundRoleFlags ne = MissingGroundRoleFlags::None,
    MissingGroundRoleFlags sw = MissingGroundRoleFlags::None) noexcept {
  return evaluateMissingGroundWithReason(
      self, MissingGroundNeighbors{.n = n,
                                   .e = e,
                                   .s = s,
                                   .w = w,
                                   .se = se,
                                   .nw = nw,
                                   .ne = ne,
                                   .sw = sw});
}

[[nodiscard]] constexpr bool
isMissingGround(MissingGroundRoleFlags self,
                const MissingGroundNeighbors &nb) noexcept {
  return evaluateMissingGroundWithReason(self, nb) != MissingGroundReason::None;
}

[[nodiscard]] constexpr bool isMissingGround(
    MissingGroundRoleFlags self, MissingGroundRoleFlags n,
    MissingGroundRoleFlags e, MissingGroundRoleFlags s,
    MissingGroundRoleFlags w, MissingGroundRoleFlags se,
    MissingGroundRoleFlags nw = MissingGroundRoleFlags::None,
    MissingGroundRoleFlags ne = MissingGroundRoleFlags::None,
    MissingGroundRoleFlags sw = MissingGroundRoleFlags::None) noexcept {
  return evaluateMissingGroundWithReason(self, n, e, s, w, se, nw, ne, sw) !=
         MissingGroundReason::None;
}

[[nodiscard]] constexpr std::string_view
missingGroundReasonText(MissingGroundReason reason) noexcept {
  switch (reason) {
  case MissingGroundReason::Functional:
    return "functional tile without ground";
  case MissingGroundReason::MaskedByCarpetOrContent:
    return "masked by carpet/content";
  case MissingGroundReason::OccludedBehindBarrier:
    return "occluded behind wall/mountain";
  case MissingGroundReason::InteriorWall:
    return "interior wall without ground";
  case MissingGroundReason::SealedPocket:
    return "sealed pocket without ground";
  case MissingGroundReason::SurroundedInterior:
    return "surrounded interior without ground";
  case MissingGroundReason::None:
  default:
    return "missing ground";
  }
}

} // namespace MapEditor::Domain::Search
