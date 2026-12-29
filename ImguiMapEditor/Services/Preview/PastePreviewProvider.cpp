#include "PastePreviewProvider.h"
#include "PreviewInternalHelpers.h"
#include <algorithm>

namespace MapEditor::Services::Preview {

PastePreviewProvider::PastePreviewProvider(
    const std::vector<Domain::CopyBuffer::CopiedTile> &copiedTiles)
    : copiedTiles_(&copiedTiles) {
  buildPreview();
}

bool PastePreviewProvider::isActive() const {
  return copiedTiles_ != nullptr && !copiedTiles_->empty();
}

Domain::Position PastePreviewProvider::getAnchorPosition() const {
  return anchor_;
}

const std::vector<PreviewTileData> &PastePreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds PastePreviewProvider::getBounds() const { return bounds_; }

void PastePreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  anchor_ = cursor;
}

std::optional<PreviewFootprintMaskView>
PastePreviewProvider::getFootprintMask() const {
  if (relativeMask_.empty()) {
    return std::nullopt;
  }
  return PreviewFootprintMaskView{
      .mask = &relativeMask_,
      .origin = anchor_,
      .is_world_space = false,
      .is_destructive = false,
      .is_invalid = false,
      .zone_color = 0u,
      .use_map_bounds = true,
  };
}

void PastePreviewProvider::buildPreview() {
  tiles_.clear();
  relativeMask_.clear();
  bounds_ = PreviewBounds{};

  if (!copiedTiles_ || copiedTiles_->empty()) {
    return;
  }

  tiles_.reserve(copiedTiles_->size());
  bool first = true;

  for (const auto &ct : *copiedTiles_) {
    if (!ct.tile) {
      continue;
    }

    PreviewTileData previewTile;
    previewTile.relativePosition = ct.relative_pos;

    // Add ground if present
    if (ct.tile->hasGround()) {
      if (const auto *ground = ct.tile->getGround()) {
        previewTile.addItem(ground->getServerId(),
                            static_cast<uint16_t>(ground->getSubtype()));
      }
    }

    // Add all items in ascending stack order
    for (const auto &itemPtr : ct.tile->getItems()) {
      if (itemPtr) {
        previewTile.addItem(itemPtr->getServerId(),
                            static_cast<uint16_t>(itemPtr->getSubtype()));
      }
    }

    // Add creature if present (preserve outfit + direction for colliding NPCs)
    if (ct.tile->hasCreature()) {
      copyCreatureToPreview(previewTile, ct.tile->getCreature());
    }

    // Add spawn if present (preserve effective radius and NPC-only color)
    if (ct.tile->hasSpawn()) {
      if (const auto *spawn = ct.tile->getSpawn()) {
        previewTile.has_spawn = true;
        previewTile.spawn_is_npc = spawn->isNpcOnly();
        previewTile.spawn_radius =
            spawn->isNpcOnly() ? spawn->effectiveRadius(true, true)
                               : spawn->effectiveRadius(false, false);
      }
    }

    previewTile.preview_flags = ct.tile->getFlags();

    if (!previewTile.empty()) {
      if (first) {
        bounds_.minX = bounds_.maxX = ct.relative_pos.x;
        bounds_.minY = bounds_.maxY = ct.relative_pos.y;
        bounds_.minZ = bounds_.maxZ = ct.relative_pos.z;
        first = false;
      } else {
        bounds_.expand(ct.relative_pos);
      }

      (void)relativeMask_.set(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
}

} // namespace MapEditor::Services::Preview
