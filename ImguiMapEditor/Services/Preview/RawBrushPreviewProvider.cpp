#include "RawBrushPreviewProvider.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"

namespace MapEditor {
namespace Services {
namespace Preview {

RawBrushPreviewProvider::RawBrushPreviewProvider(
    uint32_t itemId, uint16_t subtype, const BrushSettingsService *brushSettings,
    const Domain::ChunkedMap *map,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const ClientDataService *clientData)
    : itemId_(itemId), subtype_(subtype), brushSettings_(brushSettings),
      map_(map), registry_(registry), clientData_(clientData) {
  buildPreview();
}

bool RawBrushPreviewProvider::isActive() const { return itemId_ > 0; }

Domain::Position RawBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool RawBrushPreviewProvider::checkSettingsChanged() const {
  if (!customPositions_.empty() || !brushSettings_) {
    return false;
  }
  auto offsets = brushSettings_->getBrushOffsets();
  return offsets != cachedOffsets_;
}

const std::vector<PreviewTileData> &RawBrushPreviewProvider::getTiles() const {
  // Check if brush settings changed since last build
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  // Lazy regeneration if needed
  if (needsRegen_) {
    buildPreview();
  }
  return tiles_;
}

PreviewBounds RawBrushPreviewProvider::getBounds() const { return bounds_; }

PreviewStyle RawBrushPreviewProvider::getStyle() const {
  return PreviewStyle::Ghost;
}

void RawBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    if ((modifiers_ & Brushes::Modifiers::Alt) != 0 ||
        !customPositions_.empty()) {
      needsRegen_ = true;
    }
  }
}

void RawBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  if (modifiers != modifiers_) {
    modifiers_ = modifiers;
    needsRegen_ = true;
  }
}

void RawBrushPreviewProvider::regenerate() { buildPreview(); }

void RawBrushPreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;

  if (itemId_ == 0) {
    cachedOffsets_.clear();
    return;
  }

  auto offsets = brushSettings_ ? brushSettings_->getBrushOffsets()
                                : std::vector<std::pair<int, int>>{{0, 0}};
  if (!customPositions_.empty()) {
    offsets.clear();
    offsets.reserve(customPositions_.size());
    for (const auto &p : customPositions_) {
      offsets.emplace_back(p.x - anchor_.x, p.y - anchor_.y);
    }
  }

  // Cache actual offsets for change detection
  cachedOffsets_ = offsets;

  const bool altActive = (modifiers_ & Brushes::Modifiers::Alt) != 0;
  const Domain::ItemType *type =
      clientData_
          ? clientData_->getItemTypeByServerId(static_cast<uint16_t>(itemId_))
          : nullptr;
  const bool filterAltGround =
      altActive && map_ != nullptr && type != nullptr && type->isGround();

  Brushes::DrawContext::AltGroundReplaceState altReplace;
  Brushes::DrawContext filterCtx;
  if (filterAltGround) {
    altReplace = Brushes::Types::captureAltGroundReplaceState(
        registry_, map_->getTile(anchor_));
    filterCtx.modifiers = modifiers_;
    filterCtx.altReplace = &altReplace;
    filterCtx.brushRegistry = registry_;
  }

  for (const auto &[dx, dy] : offsets) {
    if (filterAltGround) {
      const Domain::Position pos{anchor_.x + dx, anchor_.y + dy, anchor_.z};
      const Domain::Tile *tile = map_->getTile(pos);
      if (tile) {
        if (Brushes::Types::shouldSkipAltGroundPlacement(registry_, *tile,
                                                         filterCtx)) {
          continue;
        }
      } else if (!altReplace.emptyOnly) {
        continue;
      }
    }

    PreviewTileData tile(dx, dy, 0); // Relative position
    tile.addItem(itemId_, subtype_);
    tiles_.push_back(std::move(tile));
    bounds_.expand(dx, dy, 0);
  }

  if (tiles_.empty()) {
    PreviewTileData fallback(0, 0, 0);
    fallback.addItem(itemId_, subtype_);
    tiles_.push_back(std::move(fallback));
    bounds_.expand(0, 0, 0);
  }
}

} // namespace Preview
} // namespace Services
} // namespace MapEditor
