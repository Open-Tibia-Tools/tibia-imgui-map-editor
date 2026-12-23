#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <limits>
#include <vector>

namespace MapEditor::Services::Preview {

namespace {

constexpr uint32_t kEraserFootprintColor = 0x60FF4444u;
constexpr uint32_t kEraserSuperFootprintColor = 0x80FF2222u;
constexpr uint32_t kCtrlEraseFootprintColor = 0x55FF4444u;
constexpr uint32_t kOptionalBorderColor = 0x80D7C45Au;

bool altReplaceEquals(
    const std::optional<Brushes::DrawContext::AltGroundReplaceState> &a,
    const std::optional<Brushes::DrawContext::AltGroundReplaceState> &b) noexcept {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  if (!a.has_value()) {
    return true;
  }
  return a->active == b->active && a->emptyOnly == b->emptyOnly &&
         a->replaceBrush == b->replaceBrush &&
         a->replaceRawGroundId == b->replaceRawGroundId;
}

bool canDrawOptionalBorder(const ::MapEditor::Brushes::IBrush *brush,
                           const Domain::ChunkedMap &map,
                           const Domain::Position &pos, bool forcePlace) {
  if (const auto *optBrush =
          dynamic_cast<const ::MapEditor::Brushes::OptionalBorderBrush *>(brush)) {
    return optBrush->canDraw(map, pos, forcePlace);
  }
  return brush && brush->canDraw(map, pos);
}

bool isGroundOrRawGroundBrush(const Brushes::IBrush *brush,
                              const ClientDataService *clientData) {
  if (!brush) {
    return false;
  }
  if (brush->getType() == Brushes::BrushType::Ground) {
    return true;
  }
  if (brush->getType() == Brushes::BrushType::Raw && clientData) {
    const uint16_t id = brush->getPreviewItemId();
    if (const auto *type =
            id != 0 ? clientData->getItemTypeByServerId(id) : nullptr) {
      return type->isGround();
    }
  }
  return false;
}

void appendTileItems(PreviewTileData &previewTile, const Domain::Tile &tile) {
  if (const auto *ground = tile.getGround()) {
    previewTile.addItem(ground->getServerId(), ground->getCount());
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      previewTile.addItem(item->getServerId(), item->getCount());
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

void AutoborderBrushPreviewProvider::setLatchedAltReplace(
    std::optional<Brushes::DrawContext::AltGroundReplaceState> state) {
  if (!altReplaceEquals(latchedAltReplace_, state)) {
    latchedAltReplace_ = state;
    needsRegen_ = true;
  }
}

const std::vector<PreviewTileData> &
AutoborderBrushPreviewProvider::getTiles() const {
  if (brushSettings_) {
    const auto shape = brushSettings_->getBrushShape();
    const int sizeX = brushSettings_->getBrushSizeX();
    const int sizeY = brushSettings_->getBrushSizeY();
    const bool exact = brushSettings_->isExactBrushSize();
    const bool aspectLocked = brushSettings_->isBrushAspectRatioLocked();
    const bool autoBorder = brushSettings_->getAutoBorder();
    const bool alwaysOptional = brushSettings_->getAlwaysApplyOptionalBorder();
    const bool protectWalls = brushSettings_->getProtectWalls();
    const bool protectMountains = brushSettings_->getProtectMountains();
    const bool previewBorder = brushSettings_->getPreviewBorder();
    const bool leaveUnique = brushSettings_->getEraserLeaveUniqueItems();
    const bool drawBelow = brushSettings_->isDrawOnFloorBelow();
    const int belowOx = brushSettings_->getFloorBelowOffsetX();
    const int belowOy = brushSettings_->getFloorBelowOffsetY();
    const uint32_t expHash =
        hashExperimentalConfig(brushSettings_->getExperimentalAutoborder());
    const bool footprintChanged =
        customPositions_.empty() &&
        (shape != cachedShape_ || sizeX != cachedSizeX_ ||
         sizeY != cachedSizeY_ || exact != cachedExact_ ||
         aspectLocked != cachedAspectLocked_);
    const bool settingsChanged =
        autoBorder != cachedAutoBorder_ ||
        alwaysOptional != cachedAlwaysApplyOptionalBorder_ ||
        protectWalls != cachedProtectWalls_ ||
        protectMountains != cachedProtectMountains_ ||
        previewBorder != cachedPreviewBorder_ ||
        leaveUnique != cachedLeaveUnique_ ||
        drawBelow != cachedDrawOnFloorBelow_ ||
        belowOx != cachedFloorBelowOffsetX_ ||
        belowOy != cachedFloorBelowOffsetY_ ||
        expHash != cachedExpConfigHash_;
    if (footprintChanged || settingsChanged) {
      needsRegen_ = true;
    }
  }
  if (map_ && map_->getRevision() != cachedMapRevision_) {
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
    return positions;
  }

  const bool forceSquare = brush_->getType() == Brushes::BrushType::Spawn;
  const auto offsets = brushSettings_->getBrushOffsets(forceSquare);

  const bool isWallLikePerimeter =
      brush_->getType() == Brushes::BrushType::Wall;
  if (isWallLikePerimeter && offsets.size() > 1) {
    int minDx = offsets.front().first, maxDx = minDx;
    int minDy = offsets.front().second, maxDy = minDy;
    for (const auto &[ox, oy] : offsets) {
      minDx = std::min(minDx, ox); maxDx = std::max(maxDx, ox);
      minDy = std::min(minDy, oy); maxDy = std::max(maxDy, oy);
    }
    const size_t w = static_cast<size_t>(maxDx - minDx + 1);
    const size_t h = static_cast<size_t>(maxDy - minDy + 1);
    std::vector<uint8_t> mask(w * h, 0u);
    for (const auto &[ox, oy] : offsets) {
      mask[static_cast<size_t>(oy - minDy) * w + static_cast<size_t>(ox - minDx)] = 1u;
    }
    auto hasOffset = [&](int dx, int dy) noexcept -> bool {
      if (dx < minDx || dx > maxDx || dy < minDy || dy > maxDy) return false;
      return mask[static_cast<size_t>(dy - minDy) * w + static_cast<size_t>(dx - minDx)] != 0u;
    };
    positions.reserve(offsets.size());
    for (const auto &[dx, dy] : offsets) {
      if (!hasOffset(dx - 1, dy) || !hasOffset(dx + 1, dy) ||
          !hasOffset(dx, dy - 1) || !hasOffset(dx, dy + 1)) {
        positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
      }
    }
    if (positions.empty()) {
      positions.push_back(anchor_);
    }
    return positions;
  }

  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
  }
  return positions;
}

void AutoborderBrushPreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;
  if (++contentRevision_ == 0) {
    contentRevision_ = 1;
  }

  if (!brush_ || !map_) {
    return;
  }

  cachedMapRevision_ = map_->getRevision();
  const Autoborder::AutoborderExperimentalConfig *expCfg = nullptr;
  if (brushSettings_) {
    cachedShape_ = brushSettings_->getBrushShape();
    cachedSizeX_ = brushSettings_->getBrushSizeX();
    cachedSizeY_ = brushSettings_->getBrushSizeY();
    cachedExact_ = brushSettings_->isExactBrushSize();
    cachedAspectLocked_ = brushSettings_->isBrushAspectRatioLocked();
    cachedAutoBorder_ = brushSettings_->getAutoBorder();
    cachedAlwaysApplyOptionalBorder_ =
        brushSettings_->getAlwaysApplyOptionalBorder();
    cachedProtectWalls_ = brushSettings_->getProtectWalls();
    cachedProtectMountains_ = brushSettings_->getProtectMountains();
    cachedPreviewBorder_ = brushSettings_->getPreviewBorder();
    cachedLeaveUnique_ = brushSettings_->getEraserLeaveUniqueItems();
    cachedDrawOnFloorBelow_ = brushSettings_->isDrawOnFloorBelow();
    cachedFloorBelowOffsetX_ = brushSettings_->getFloorBelowOffsetX();
    cachedFloorBelowOffsetY_ = brushSettings_->getFloorBelowOffsetY();
    expCfg = &brushSettings_->getExperimentalAutoborder();
    cachedExpConfigHash_ = hashExperimentalConfig(*expCfg);
  }

  const auto brushType = brush_->getType();
  const bool isEraser = (brushType == Brushes::BrushType::Eraser);
  const bool isCtrl = (modifiers_ & Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (modifiers_ & Brushes::Modifiers::Alt) != 0u;
  const bool isEraseMode = isCtrl;
  const uint32_t eraserTint =
      isCtrl ? kEraserSuperFootprintColor : kEraserFootprintColor;

  std::vector<Domain::Position> positions = getPlacementPositions();

  const bool floorBelowActive =
      brushType == Brushes::BrushType::Ground && brushSettings_ &&
      brushSettings_->isDrawOnFloorBelow() && !isEraseMode && !isAlt &&
      anchor_.z < Config::Map::MAX_FLOOR;
  const auto *carpetBrush =
      (brushType == Brushes::BrushType::Carpet)
          ? dynamic_cast<const ::MapEditor::Brushes::CarpetBrush *>(brush_)
          : nullptr;
  const bool borderArtActive =
      expCfg && expCfg->enable_border_art &&
      ((brushType == Brushes::BrushType::Ground && !floorBelowActive) ||
       (carpetBrush && Autoborder::supportsDualGridCarpet(*carpetBrush)));

  if (floorBelowActive) {
    buildFloorBelowPreview(positions, expCfg);
    return;
  }

  if (isEraser && brushSettings_ &&
      (!brushSettings_->getAutoBorder() || !brushSettings_->getPreviewBorder())) {
    tiles_.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = eraserTint;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
    return;
  }

  Autoborder::PlacementIntent intent;
  intent.brush = brush_;
  intent.mode = isEraseMode ? Autoborder::PlacementMode::Erase
                            : Autoborder::PlacementMode::Draw;
  intent.experimentalConfig = expCfg;
  intent.seed = currentSeedValue();
  intent.anchorPos = anchor_;
  intent.context.isDragging = false;
  intent.context.modifiers = modifiers_;
  intent.context.forcePlace =
      (brushType == Brushes::BrushType::OptionalBorder)
          ? ((modifiers_ & Brushes::Modifiers::Alt) != 0u)
          : Brushes::Modifiers::isForcePlace(modifiers_);
  intent.context.brushSettings =
      const_cast<BrushSettingsService *>(brushSettings_);
  intent.context.brushRegistry = registry_;
  intent.context.clientData = clientData_;
  intent.context.experimentalConfig = expCfg;
  intent.context.activeStrokeBrush = brush_;
  intent.context.protectWalls =
      brushSettings_ ? brushSettings_->getProtectWalls() : false;
  intent.context.protectMountains =
      brushSettings_ ? brushSettings_->getProtectMountains() : false;
  intent.context.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Brushes::InvalidBrushId;
  intent.positions = std::move(positions);

  Brushes::DrawContext::AltGroundReplaceState altReplace;
  const bool useLatchedAlt =
      latchedAltReplace_.has_value() && latchedAltReplace_->active;
  const bool altReplaceActive =
      !isEraseMode && !borderArtActive &&
      isGroundOrRawGroundBrush(brush_, clientData_) &&
      (isAlt || useLatchedAlt);
  if (altReplaceActive) {
    altReplace = useLatchedAlt
                     ? *latchedAltReplace_
                     : Brushes::Types::captureAltGroundReplaceState(
                           registry_, map_->getTile(anchor_));
    intent.context.modifiers |= Brushes::Modifiers::Alt;
    intent.context.isDragging = true;
    intent.context.altReplace = &altReplace;
  }

  const bool useDirectDraw =
      brushSettings_ && !brushSettings_->getAutoBorder() &&
      brushType != Brushes::BrushType::OptionalBorder && !borderArtActive;
  const bool structureProtectionActive =
      (brushType == Brushes::BrushType::Ground ||
       brushType == Brushes::BrushType::Carpet) &&
      (intent.context.protectWalls || intent.context.protectMountains);
  if (useDirectDraw) {
    buildDirectDrawPreview(intent, isEraseMode);
    if (tiles_.empty() && !altReplaceActive && !structureProtectionActive) {
      appendFallbackFootprintPreview(intent.positions, isEraseMode);
    }
    return;
  }

  const auto diffs = engine_.planPreview(*map_, intent);
  const bool showFootprintOverlay = isEraser || isEraseMode;
  const uint32_t footprintTint = isEraser ? eraserTint : kCtrlEraseFootprintColor;
  const bool isOptBorderDraw =
      (brushType == Brushes::BrushType::OptionalBorder) && !isEraseMode;

  tiles_.reserve(diffs.size() +
                 ((showFootprintOverlay || isOptBorderDraw)
                      ? intent.positions.size()
                      : 0u));
  std::vector<Domain::Position> sortedFootprint;
  std::vector<uint8_t> emittedMask;
  if (showFootprintOverlay || isOptBorderDraw) {
    sortedFootprint = intent.positions;
    std::sort(sortedFootprint.begin(), sortedFootprint.end());
    sortedFootprint.erase(
        std::unique(sortedFootprint.begin(), sortedFootprint.end()),
        sortedFootprint.end());
    emittedMask.assign(sortedFootprint.size(), 0u);
  }
  auto markIfInFootprint = [&](const Domain::Position &pos) noexcept -> bool {
    if (sortedFootprint.empty()) {
      return false;
    }
    const auto it =
        std::lower_bound(sortedFootprint.begin(), sortedFootprint.end(), pos);
    if (it == sortedFootprint.end() || *it != pos) {
      return false;
    }
    emittedMask[static_cast<size_t>(it - sortedFootprint.begin())] = 1u;
    return true;
  };

  for (const auto &diff : diffs) {
    const bool inFootprint = markIfInFootprint(diff.position);
    if (!diff.after && !inFootprint) {
      continue;
    }

    PreviewTileData previewTile(diff.position.x - anchor_.x,
                                diff.position.y - anchor_.y,
                                diff.position.z - anchor_.z);
    if (diff.after) {
      appendTileItems(previewTile, *diff.after);
    }
    if (inFootprint) {
      if (showFootprintOverlay) {
        previewTile.zone_color = footprintTint;
      } else if (isOptBorderDraw &&
                 !canDrawOptionalBorder(brush_, *map_, diff.position,
                                        intent.context.forcePlace)) {
        previewTile.zone_color = kOptionalBorderColor;
        previewTile.is_invalid = true;
      }
    }
    if (previewTile.empty()) {
      continue;
    }

    bounds_.expand(previewTile.relativePosition);
    tiles_.push_back(std::move(previewTile));
  }

  if (showFootprintOverlay) {
    for (size_t i = 0; i < sortedFootprint.size(); ++i) {
      if (emittedMask[i] != 0u) {
        continue;
      }
      const auto &pos = sortedFootprint[i];
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = footprintTint;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  } else if (isOptBorderDraw) {
    for (size_t i = 0; i < sortedFootprint.size(); ++i) {
      if (emittedMask[i] != 0u) {
        continue;
      }
      const auto &pos = sortedFootprint[i];
      if (!canDrawOptionalBorder(brush_, *map_, pos, intent.context.forcePlace)) {
        PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                    pos.z - anchor_.z);
        previewTile.zone_color = kOptionalBorderColor;
        previewTile.is_invalid = true;
        bounds_.expand(previewTile.relativePosition);
        tiles_.push_back(std::move(previewTile));
      }
    }
  }

  if (tiles_.empty() && !altReplaceActive && !borderArtActive &&
      !structureProtectionActive) {
    appendFallbackFootprintPreview(intent.positions, isEraseMode);
  }
}

} // namespace MapEditor::Services::Preview
