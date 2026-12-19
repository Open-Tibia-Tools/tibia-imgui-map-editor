#pragma once

#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include <vector>

namespace MapEditor::Services::UiSpriteDetail {

struct DecodedGridPart {
  int cx = 0;
  int cy = 0;
  IO::DecodedSprite spr;
};

[[nodiscard]] SpriteFrame
compositeGridParts(const std::vector<DecodedGridPart> &parts,
                   const std::vector<int> &col_widths,
                   const std::vector<int> &row_heights,
                   const OccupiedGridBounds &bounds);

} // namespace MapEditor::Services::UiSpriteDetail
