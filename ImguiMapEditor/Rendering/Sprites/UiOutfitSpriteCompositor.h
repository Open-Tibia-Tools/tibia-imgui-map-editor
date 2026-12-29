#pragma once

#include "Domain/Outfit.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include <cstdint>

namespace MapEditor::Services {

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

  [[nodiscard]] static SpriteFrame
  composeFrame(IO::ISpriteSource *sprite_source,
               const IO::DatItemFragment *outfit_data,
               const Domain::Outfit &outfit, int dir = 2, int body_frame = 0,
               bool body_walking = false,
               const IO::DatItemFragment *mount_data = nullptr,
               int mount_frame = 0, bool mount_walking = false);
};

} // namespace MapEditor::Services
