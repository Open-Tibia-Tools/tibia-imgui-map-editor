#pragma once

#include "Domain/Tile.h"
#include <array>

namespace MapEditor::Services::TileMetadata {

inline constexpr std::array<Domain::TileFlag, 5> kZoneBrushFlags{{
    Domain::TileFlag::ProtectionZone,
    Domain::TileFlag::NoPvp,
    Domain::TileFlag::NoLogout,
    Domain::TileFlag::PvpZone,
    Domain::TileFlag::Refresh,
}};

inline void copyGroundMetadata(const Domain::Tile &src, Domain::Tile &dst) {
  Domain::TileFlag flags = src.getFlags();
  if (dst.isHouseTile()) {
    flags |= Domain::TileFlag::ProtectionZone;
  }
  dst.setFlags(flags);

  for (const auto flag : kZoneBrushFlags) {
    dst.setZoneBrushId(flag, src.getZoneBrushId(flag));
  }
}

inline void clearGroundMetadata(Domain::Tile &tile) {
  const bool keepHousePz = tile.isHouseTile();
  const bool hadPz = tile.hasFlag(Domain::TileFlag::ProtectionZone);
  const auto keptPzBrushId =
      keepHousePz ? tile.getZoneBrushId(Domain::TileFlag::ProtectionZone)
                  : Brushes::InvalidBrushId;

  tile.setFlags((keepHousePz && hadPz) ? Domain::TileFlag::ProtectionZone
                                       : Domain::TileFlag::None);
  for (const auto flag : kZoneBrushFlags) {
    if (keepHousePz && flag == Domain::TileFlag::ProtectionZone) {
      tile.setZoneBrushId(flag, keptPzBrushId);
      continue;
    }
    tile.setZoneBrushId(flag, Brushes::InvalidBrushId);
  }
}

inline void applyGroundMetadataOnPaste(const Domain::Tile &src,
                                       Domain::Tile &dst, bool replace_mode,
                                       bool ground_was_pasted) {
  if (replace_mode) {
    clearGroundMetadata(dst);
  }
  if (ground_was_pasted) {
    if (!replace_mode) {
      clearGroundMetadata(dst);
    }
    copyGroundMetadata(src, dst);
  }
}

} // namespace MapEditor::Services::TileMetadata
