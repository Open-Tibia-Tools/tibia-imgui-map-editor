#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>

namespace MapEditor::Services::Preview {

namespace {

constexpr uint32_t kEraserFootprintColor = 0x60FF4444u;
constexpr uint32_t kEraserSuperFootprintColor = 0x80FF2222u;

bool containsPosition(const std::vector<Domain::Position> &positions,
                      const Domain::Position &pos) noexcept {
  return std::find(positions.begin(), positions.end(), pos) != positions.end();
}

void appendEraserFootprintTiles(
    const Domain::Position &anchor,
    const std::vector<Domain::Position> &positions, uint32_t tintArgb,
    std::vector<PreviewTileData> &tiles, PreviewBounds &bounds) {
  tiles.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                pos.z - anchor.z);
    previewTile.zone_color = tintArgb;
    bounds.expand(previewTile.relativePosition);
    tiles.push_back(std::move(previewTile));
  }
}

void appendTileItems(PreviewTileData &previewTile, const Domain::Tile &tile) {
  if (const auto *ground = tile.getGround()) {
    previewTile.addItem(ground->getServerId(), ground->getCount());
  }

  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    previewTile.addItem(item->getServerId(), item->getCount());
  }
}

void appendFallbackFootprintPreview(
    const Brushes::IBrush *brush, const Domain::ChunkedMap *map,
    const Domain::Position &anchor,
    const std::vector<Domain::Position> &positions,
    std::vector<PreviewTileData> &tiles, PreviewBounds &bounds) {
  if (!brush || !map) {
    return;
  }

  constexpr uint32_t kOptionalBorderColor = 0x80D7C45A;
  const auto type = brush->getType();

  if (type == Brushes::BrushType::OptionalBorder) {
    tiles.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                  pos.z - anchor.z);
      previewTile.zone_color = kOptionalBorderColor;
      bounds.expand(previewTile.relativePosition);
      tiles.push_back(std::move(previewTile));
    }
    return;
  }

  if (type != Brushes::BrushType::WallDecoration &&
      type != Brushes::BrushType::Ground && type != Brushes::BrushType::Wall &&
      type != Brushes::BrushType::Carpet && type != Brushes::BrushType::Table) {
    return;
  }

  const uint16_t fallbackId = brush->getPreviewItemId();
  tiles.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                pos.z - anchor.z);
    if (const auto *t = map->getTile(pos)) {
      if (type == Brushes::BrushType::Ground) {
        if (t->getGround() && brush->ownsItem(t->getGround())) {
          previewTile.addItem(t->getGround()->getServerId(),
                              t->getGround()->getCount());
        } else if (fallbackId != 0) {
          previewTile.addItem(fallbackId);
        }
      } else {
        for (const auto &item : t->getItems()) {
          if (item && brush->ownsItem(item.get())) {
            previewTile.addItem(item->getServerId(), item->getCount());
          }
        }
        if (previewTile.empty() && fallbackId != 0) {
          previewTile.addItem(fallbackId);
        }
      }
    } else if (fallbackId != 0) {
      previewTile.addItem(fallbackId);
    }

    if (!previewTile.empty()) {
      bounds.expand(previewTile.relativePosition);
      tiles.push_back(std::move(previewTile));
    }
  }
}

} // namespace

AutoborderBrushPreviewProvider::AutoborderBrushPreviewProvider(
    const Brushes::IBrush *brush, const BrushSettingsService *brushSettings,
    const Domain::ChunkedMap *map, const Brushes::BrushRegistry *registry,
    const ClientDataService *clientData)
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      registry_(registry), clientData_(clientData) {
  buildPreview();
}

bool AutoborderBrushPreviewProvider::isActive() const {
  return brush_ != nullptr && map_ != nullptr;
}

void AutoborderBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    needsRegen_ = true;
  }
}

void AutoborderBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  if (modifiers != modifiers_) {
    modifiers_ = modifiers;
    needsRegen_ = true;
  }
}

const std::vector<PreviewTileData> &
AutoborderBrushPreviewProvider::getTiles() const {
  if (brushSettings_) {
    const bool autoBorder = brushSettings_->getAutoBorder();
    const bool previewBorder = brushSettings_->getPreviewBorder();
    const bool leaveUnique = brushSettings_->getEraserLeaveUniqueItems();
    const bool settingsChanged =
        autoBorder != cachedAutoBorder_ ||
        previewBorder != cachedPreviewBorder_ ||
        leaveUnique != cachedLeaveUnique_;
    if (customPositions_.empty()) {
      const bool forceSquare =
          brush_ && (brush_->getType() == ::MapEditor::Brushes::BrushType::Spawn);
      auto offsets = brushSettings_->getBrushOffsets(forceSquare);
      if (offsets != cachedOffsets_ || settingsChanged) {
        needsRegen_ = true;
      }
    } else if (settingsChanged) {
      needsRegen_ = true;
    }
  }
  if (map_ && brush_ &&
      brush_->getType() == ::MapEditor::Brushes::BrushType::Eraser &&
      map_->getRevision() != cachedMapRevision_) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  }
  return tiles_;
}

PreviewStyle AutoborderBrushPreviewProvider::getStyle() const {
  return brushSettings_ && brushSettings_->getPreviewBorder()
             ? PreviewStyle::Outline
             : PreviewStyle::Ghost;
}

std::vector<Domain::Position>
AutoborderBrushPreviewProvider::getPlacementPositions() const {
  if (!customPositions_.empty()) {
    return customPositions_;
  }
  std::vector<Domain::Position> positions;
  if (!brushSettings_ || !brush_) {
    positions.push_back(anchor_);
    cachedOffsets_ = {{0, 0}};
    return positions;
  }

  const bool forceSquare = brush_->getType() == ::MapEditor::Brushes::BrushType::Spawn;
  cachedOffsets_ = brushSettings_->getBrushOffsets(forceSquare);

  const bool isWallLikePerimeter =
      brush_->getType() == ::MapEditor::Brushes::BrushType::Wall;

  if (isWallLikePerimeter && cachedOffsets_.size() > 1) {
    auto hasOffset = [&](int dx, int dy) {
      for (const auto &[ox, oy] : cachedOffsets_) {
        if (ox == dx && oy == dy)
          return true;
      }
      return false;
    };

    auto isPerimeter = [&](int dx, int dy) {
      return !hasOffset(dx - 1, dy) || !hasOffset(dx + 1, dy) ||
             !hasOffset(dx, dy - 1) || !hasOffset(dx, dy + 1);
    };

    positions.reserve(cachedOffsets_.size());
    for (const auto &[dx, dy] : cachedOffsets_) {
      if (isPerimeter(dx, dy)) {
        positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
      }
    }
    if (positions.empty()) {
      positions.push_back(anchor_);
    }
    return positions;
  }

  positions.reserve(cachedOffsets_.size());
  for (const auto &[dx, dy] : cachedOffsets_) {
    positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
  }
  return positions;
}

void AutoborderBrushPreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;

  if (!brush_ || !map_) {
    return;
  }

  cachedMapRevision_ = map_->getRevision();
  if (brushSettings_) {
    cachedAutoBorder_ = brushSettings_->getAutoBorder();
    cachedPreviewBorder_ = brushSettings_->getPreviewBorder();
    cachedLeaveUnique_ = brushSettings_->getEraserLeaveUniqueItems();
  }

  const bool isEraser = (brush_->getType() == Brushes::BrushType::Eraser);
  const bool isCtrlSuperErase =
      isEraser && ((modifiers_ & Brushes::Modifiers::Ctrl) != 0u);
  const uint32_t eraserTint =
      isCtrlSuperErase ? kEraserSuperFootprintColor : kEraserFootprintColor;

  Autoborder::PlacementIntent intent;
  intent.brush = brush_;
  intent.mode = isCtrlSuperErase ? Autoborder::PlacementMode::Erase
                                 : Autoborder::PlacementMode::Draw;
  intent.context.isDragging = false;
  intent.context.modifiers = modifiers_;
  intent.context.forcePlace = Brushes::Modifiers::isForcePlace(modifiers_);
  intent.context.brushSettings = const_cast<BrushSettingsService *>(brushSettings_);
  intent.context.brushRegistry = registry_;
  intent.context.clientData = clientData_;
  intent.context.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Brushes::InvalidBrushId;
  intent.positions = getPlacementPositions();

  if (isEraser && brushSettings_ &&
      (!brushSettings_->getAutoBorder() || !brushSettings_->getPreviewBorder())) {
    appendEraserFootprintTiles(anchor_, intent.positions, eraserTint, tiles_,
                               bounds_);
    return;
  }

  Brushes::DrawContext::AltGroundReplaceState altReplace;
  if (brush_->getType() == Brushes::BrushType::Ground &&
      (modifiers_ & Brushes::Modifiers::Alt) != 0 && registry_) {
    altReplace = Brushes::Types::captureAltGroundReplaceState(
        registry_, map_->getTile(anchor_));
    intent.context.isDragging = true;
    intent.context.altReplace = &altReplace;
  }

  const bool useDirectDraw =
      brushSettings_ && !brushSettings_->getAutoBorder();

  if (useDirectDraw) {
    uint32_t seed = Utils::kFnvOffsetBasis;
    Utils::mixSeed(seed, brush_->getName());
    Utils::mixSeed(seed, static_cast<uint32_t>(brush_->getType()));
    Utils::mixSeed(seed, intent.context.modifiers);
    for (const auto &pos : intent.positions) {
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
    }
    std::mt19937 localRng(seed);
    intent.context.rng = &localRng;

    Domain::ChunkedMap scratchMap;
    for (const auto &pos : intent.positions) {
      if (const auto *existingTile = map_->getTile(pos)) {
        scratchMap.setTile(pos, existingTile->clone());
      }
    }

    tiles_.reserve(intent.positions.size());
    for (const auto &pos : intent.positions) {
      if (!brush_->canDraw(scratchMap, pos)) {
        continue;
      }
      auto *tempTile = scratchMap.getOrCreateTile(pos);
      if (!tempTile) {
        continue;
      }
      const_cast<Brushes::IBrush *>(brush_)->draw(scratchMap, tempTile,
                                                  intent.context);

      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      appendTileItems(previewTile, *tempTile);
      if (!previewTile.empty()) {
        bounds_.expand(previewTile.relativePosition);
        tiles_.push_back(std::move(previewTile));
      }
    }
    if (tiles_.empty()) {
      appendFallbackFootprintPreview(brush_, map_, anchor_, intent.positions,
                                     tiles_, bounds_);
    }
    return;
  }

  const auto diffs = engine_.plan(*map_, intent);
  tiles_.reserve(diffs.size() + (isEraser ? intent.positions.size() : 0u));
  std::vector<Domain::Position> emittedEraserPositions;
  if (isEraser) {
    emittedEraserPositions.reserve(intent.positions.size());
  }
  for (const auto &diff : diffs) {
    const bool inEraserFootprint =
        isEraser && containsPosition(intent.positions, diff.position);
    if (!diff.after && !inEraserFootprint) {
      continue;
    }

    PreviewTileData previewTile(diff.position.x - anchor_.x,
                                diff.position.y - anchor_.y,
                                diff.position.z - anchor_.z);
    if (diff.after) {
      appendTileItems(previewTile, *diff.after);
    }
    if (inEraserFootprint) {
      previewTile.zone_color = eraserTint;
      emittedEraserPositions.push_back(diff.position);
    }
    if (previewTile.empty()) {
      continue;
    }

    bounds_.expand(previewTile.relativePosition);
    tiles_.push_back(std::move(previewTile));
  }
  if (isEraser) {
    for (const auto &pos : intent.positions) {
      if (containsPosition(emittedEraserPositions, pos)) {
        continue;
      }
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = eraserTint;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
  if (tiles_.empty()) {
    appendFallbackFootprintPreview(brush_, map_, anchor_, intent.positions,
                                   tiles_, bounds_);
  }
}

} // namespace MapEditor::Services::Preview
