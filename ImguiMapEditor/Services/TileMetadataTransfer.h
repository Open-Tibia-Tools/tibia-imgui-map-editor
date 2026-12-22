#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/OpaqueTileData.h"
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

inline void clearUnknownMapFlags(Domain::Tile &tile) {
  if (auto *opaque = tile.getOpaqueData();
      opaque && opaque->unknownMapFlags != 0) {
    opaque->unknownMapFlags = 0;
    if (!opaque->hasContent()) {
      tile.setOpaqueData(nullptr);
    } else {
      tile.markDirty();
    }
  }
}

inline void copyUnknownMapFlags(const Domain::Tile &src, Domain::Tile &dst) {
  clearUnknownMapFlags(dst);
  if (const auto *opaque = src.getOpaqueData();
      opaque && opaque->unknownMapFlags != 0) {
    dst.orUnknownMapFlags(opaque->unknownMapFlags);
  }
}

inline void applyHouseMetadata(Domain::ChunkedMap &map, Domain::Tile &dst,
                               uint32_t houseId,
                               ::MapEditor::Brushes::BrushId houseBrushId) {
  const Domain::Position pos = dst.getPosition();
  const uint32_t oldHouseId = dst.getHouseId();
  const uint32_t targetHouseId =
      (houseId != 0 && map.getHouse(houseId) != nullptr) ? houseId : 0u;

  if (oldHouseId != 0 && oldHouseId != targetHouseId) {
    map.removeHouseTile(oldHouseId, pos);
  }

  if (targetHouseId != 0) {
    dst.setHouseId(targetHouseId);
    dst.setHouseBrushId(houseBrushId);
    dst.addFlag(Domain::TileFlag::ProtectionZone);
    map.addHouseTile(targetHouseId, pos);
  } else {
    if (oldHouseId != 0) {
      dst.setHouseId(0);
    }
    dst.setHouseBrushId(::MapEditor::Brushes::InvalidBrushId);
  }
}

inline void clearHouseMetadata(Domain::ChunkedMap &map, Domain::Tile &tile) {
  applyHouseMetadata(map, tile, 0u, ::MapEditor::Brushes::InvalidBrushId);
}

inline void copyGroundMetadata(const Domain::Tile &src, Domain::Tile &dst) {
  Domain::TileFlag flags = src.getFlags();
  if (dst.isHouseTile()) {
    flags |= Domain::TileFlag::ProtectionZone;
  }
  dst.setFlags(flags);

  for (const auto flag : kZoneBrushFlags) {
    dst.setZoneBrushId(flag, src.getZoneBrushId(flag));
  }
  copyUnknownMapFlags(src, dst);
}

inline void copyGroundMetadataToClipboard(const Domain::Tile &src,
                                          Domain::Tile &dst) {
  copyGroundMetadata(src, dst);
  dst.setHouseId(src.getHouseId());
  dst.setHouseBrushId(src.getHouseBrushId());
}

inline void clearGroundMetadata(Domain::Tile &tile) {
  const bool keepHousePz = tile.isHouseTile();
  const bool hadPz = tile.hasFlag(Domain::TileFlag::ProtectionZone);
  const auto keptPzBrushId =
      keepHousePz ? tile.getZoneBrushId(Domain::TileFlag::ProtectionZone)
                  : ::MapEditor::Brushes::InvalidBrushId;

  tile.setFlags((keepHousePz && hadPz) ? Domain::TileFlag::ProtectionZone
                                       : Domain::TileFlag::None);
  for (const auto flag : kZoneBrushFlags) {
    if (keepHousePz && flag == Domain::TileFlag::ProtectionZone) {
      tile.setZoneBrushId(flag, keptPzBrushId);
      continue;
    }
    tile.setZoneBrushId(flag, ::MapEditor::Brushes::InvalidBrushId);
  }
  clearUnknownMapFlags(tile);
}

inline void clearGroundMetadata(Domain::ChunkedMap &map, Domain::Tile &tile) {
  clearHouseMetadata(map, tile);
  clearGroundMetadata(tile);
}

inline void transferGroundMetadataOnMove(Domain::ChunkedMap &map,
                                         Domain::Tile &from, Domain::Tile &to) {
  if (&from == &to) {
    return;
  }
  const uint32_t srcHouseId = from.getHouseId();
  const ::MapEditor::Brushes::BrushId srcHouseBrushId = from.getHouseBrushId();
  clearGroundMetadata(map, to);
  copyGroundMetadata(from, to);
  applyHouseMetadata(map, to, srcHouseId, srcHouseBrushId);
  clearGroundMetadata(map, from);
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

inline void applyGroundMetadataOnPaste(Domain::ChunkedMap &map,
                                       const Domain::Tile &src,
                                       Domain::Tile &dst, bool replace_mode,
                                       bool ground_was_pasted) {
  if (replace_mode || ground_was_pasted) {
    clearGroundMetadata(map, dst);
  }
  if (ground_was_pasted) {
    copyGroundMetadata(src, dst);
    applyHouseMetadata(map, dst, src.getHouseId(), src.getHouseBrushId());
  }
}

} // namespace MapEditor::Services::TileMetadata
