#pragma once

#include "Domain/Outfit.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Services {

struct OutfitCellSprites {
  uint8_t cx = 0;
  uint8_t cy = 0;
  uint32_t base_sprite_id = 0;
  uint32_t template_sprite_id = 0;
};

struct OutfitPartComposeSpec {
  static constexpr size_t kInlineCapacity = 16u;

  std::array<OutfitCellSprites, kInlineCapacity> inline_cells{};
  std::vector<OutfitCellSprites> overflow_cells;
  size_t cell_count = 0;
  uint8_t w = 0;
  uint8_t h = 0;
  uint8_t head = 0;
  uint8_t body = 0;
  uint8_t legs = 0;
  uint8_t feet = 0;

  void addCell(const OutfitCellSprites &cell) {
    if (cell_count < kInlineCapacity) {
      inline_cells[cell_count] = cell;
    } else {
      overflow_cells.push_back(cell);
    }
    ++cell_count;
  }

  [[nodiscard]] const OutfitCellSprites &cellAt(size_t index) const noexcept {
    return (index < kInlineCapacity) ? inline_cells[index]
                                     : overflow_cells[index - kInlineCapacity];
  }
};

struct OutfitComposeSpec {
  OutfitPartComposeSpec body;
  OutfitPartComposeSpec mount;
  int16_t mount_offset_x = 0;
  int16_t mount_offset_y = 0;
  bool mount_only = false;
  bool has_mount = false;
  bool valid = false;
};

// Stateless CPU outfit/mount compositing and cache-key collaborator for UiSpriteFactory.
class UiOutfitSpriteCompositor {
public:
  [[nodiscard]] static bool
  isMountOnlyRequest(const IO::DatItemFragment *outfit_data,
                     const Domain::Outfit &outfit,
                     const IO::DatItemFragment *mount_data) noexcept;

  [[nodiscard]] static uint64_t
  makeKey(uint32_t outfit_id, const Domain::Outfit &outfit, int dir,
          int body_frame, int mount_frame, bool body_walking,
          bool mount_walking, uint32_t mount_id) noexcept;

  [[nodiscard]] static OutfitComposeSpec
  buildComposeSpec(const IO::DatItemFragment *outfit_data,
                   const Domain::Outfit &outfit, int dir = 2,
                   int body_frame = 0, bool body_walking = false,
                   const IO::DatItemFragment *mount_data = nullptr,
                   int mount_frame = 0, bool mount_walking = false);

  [[nodiscard]] static SpriteFrame
  composeFromSpec(IO::ISpriteSource *sprite_source,
                  const OutfitComposeSpec &spec);

  [[nodiscard]] static SpriteFrame
  composeFrame(IO::ISpriteSource *sprite_source,
               const IO::DatItemFragment *outfit_data,
               const Domain::Outfit &outfit, int dir = 2, int body_frame = 0,
               bool body_walking = false,
               const IO::DatItemFragment *mount_data = nullptr,
               int mount_frame = 0, bool mount_walking = false);
};

} // namespace MapEditor::Services
