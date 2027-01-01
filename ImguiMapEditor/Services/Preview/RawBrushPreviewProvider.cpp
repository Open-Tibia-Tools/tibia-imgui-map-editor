#include "RawBrushPreviewProvider.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/RawBrush.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "PreviewService.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Domain/IClientDataProvider.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor {
namespace Services {
namespace Preview {

namespace {

constexpr size_t kMaxSimulatedTiles = Core::RenderLodPolicy::kMaxWysiwygTiles;

struct KeptItem {
  const Domain::Item *item = nullptr;
  const Domain::ItemType *type = nullptr;
};

std::optional<uint16_t> placedExplicitSubtype(
    const std::optional<RawBrushPreviewProvider::PlacedItemTraits> &traits,
    uint16_t subtype) noexcept {
  if (traits && (traits->isFluidContainer || traits->isSplash)) {
    return subtype;
  }
  return std::nullopt;
}

void appendExistingItem(PreviewTileData &previewTile, const Domain::Item &item,
                        PreviewItemRole role) {
  const uint16_t sub = static_cast<uint16_t>(item.getSubtype());
  previewTile.addItem(item.getServerId(), sub, 0.0f, sub, role);
}

PreviewTileData buildSimulatedEraseTile(int dx, int dy,
                                        const Domain::Tile *existing,
                                        uint32_t itemId) {
  PreviewTileData previewTile(dx, dy, 0);
  previewTile.zone_color = kCtrlEraseFootprintColor;
  previewTile.is_erase_footprint = true;
  if (!existing) {
    return previewTile;
  }

  bool mutated = existing->hasGround() && existing->getGround() &&
                 existing->getGround()->getServerId() == itemId;
  if (!mutated) {
    for (const auto &item : existing->getItems()) {
      if (item && item->getServerId() == itemId) {
        mutated = true;
        break;
      }
    }
  }
  if (!mutated) {
    return previewTile;
  }

  previewTile.is_erase_preview = true;
  previewTile.replace_map_hooks = true;
  if (const auto *ground = existing->getGround()) {
    if (ground->getServerId() == itemId) {
      const uint16_t sub = static_cast<uint16_t>(ground->getSubtype());
      previewTile.addRemovedItem(ground->getServerId(), sub, sub);
    } else {
      appendExistingItem(previewTile, *ground, PreviewItemRole::Surviving);
    }
  }
  for (const auto &item : existing->getItems()) {
    if (!item) {
      continue;
    }
    if (item->getServerId() == itemId) {
      const uint16_t sub = static_cast<uint16_t>(item->getSubtype());
      previewTile.addRemovedItem(item->getServerId(), sub, sub);
    } else {
      appendExistingItem(previewTile, *item, PreviewItemRole::Surviving);
    }
  }
  copyCreatureToPreview(previewTile, existing->getCreature(),
                        PreviewItemRole::Surviving);
  return previewTile;
}

PreviewTileData buildSimulatedDrawTile(
    int dx, int dy, const Domain::Tile *existing, uint32_t itemId,
    uint16_t subtype,
    const std::optional<RawBrushPreviewProvider::PlacedItemTraits> &traits,
    bool applyRawLikeSimone, const Domain::IClientDataProvider *clientData,
    std::vector<KeptItem> &keptItems) {
  const auto placedSub = placedExplicitSubtype(traits, subtype);
  if (!existing || !traits) {
    PreviewTileData previewTile(dx, dy, 0);
    previewTile.addItem(itemId, subtype, 0.0f, placedSub);
    return previewTile;
  }

  if (traits->isGround) {
    PreviewTileData previewTile(dx, dy, 0);
    previewTile.addItem(itemId, subtype, 0.0f, placedSub,
                        PreviewItemRole::Primary);
    if (existing->hasGround()) {
      previewTile.is_erase_preview = true;
    }
    if (!existing->getItems().empty() || existing->hasCreature()) {
      for (const auto &item : existing->getItems()) {
        if (item) {
          appendExistingItem(previewTile, *item,
                             PreviewItemRole::ContextExisting);
        }
      }
      copyCreatureToPreview(previewTile, existing->getCreature(),
                            PreviewItemRole::ContextExisting);
      previewTile.replace_map_hooks = true;
    }
    return previewTile;
  }

  const int newLayer = traits->renderLayer();
  const bool newOnTop = (newLayer == 3);
  const bool newOnBottom = (newLayer == 1);
  const int8_t newOrder = traits->alwaysOnTopOrder;

  keptItems.clear();
  bool simoneReplacedAny = false;
  bool hasExistingOnTop = false;
  bool existingHasElevation = false;
  if (const auto *groundType =
          resolveItemType(existing->getGround(), clientData);
      groundType && groundType->elevationPixels() > 0u) {
    existingHasElevation = true;
  }
  for (const auto &itemPtr : existing->getItems()) {
    if (!itemPtr) {
      continue;
    }
    const Domain::ItemType *itType = resolveItemType(itemPtr.get(), clientData);
    if (applyRawLikeSimone &&
        ::MapEditor::Brushes::RawBrush::isSimoneReplaceable(itType)) {
      simoneReplacedAny = true;
      continue;
    }
    if (classifyItemRenderLayer(itType) == 3) {
      hasExistingOnTop = true;
    }
    if (itType && itType->elevationPixels() > 0u) {
      existingHasElevation = true;
    }
    keptItems.push_back({itemPtr.get(), itType});
  }

  size_t insertIdx = keptItems.size();
  if (newOnBottom) {
    insertIdx = 0;
    while (insertIdx < keptItems.size()) {
      const Domain::ItemType *itType = keptItems[insertIdx].type;
      if (classifyItemRenderLayer(itType) != 1) {
        break;
      }
      if (newOrder < itType->alwaysOnTopOrder()) {
        break;
      }
      ++insertIdx;
    }
  }

  const bool existingHasHigherRenderLayer =
      newOnTop ? false
               : (newOnBottom
                      ? (insertIdx < keptItems.size() || existing->hasCreature())
                      : (hasExistingOnTop || existing->hasCreature()));

  if (!simoneReplacedAny && !existingHasHigherRenderLayer &&
      !existingHasElevation) {
    PreviewTileData previewTile(dx, dy, 0);
    previewTile.addItem(itemId, subtype, 0.0f, placedSub);
    return previewTile;
  }

  PreviewTileData previewTile(dx, dy, 0);
  if (const auto *ground = existing->getGround()) {
    appendExistingItem(previewTile, *ground, PreviewItemRole::ContextExisting);
  }
  for (size_t i = 0; i < keptItems.size(); ++i) {
    if (i == insertIdx) {
      previewTile.addItem(itemId, subtype, 0.0f, placedSub,
                          PreviewItemRole::Primary);
    }
    appendExistingItem(previewTile, *keptItems[i].item,
                       PreviewItemRole::ContextExisting);
  }
  if (insertIdx == keptItems.size()) {
    previewTile.addItem(itemId, subtype, 0.0f, placedSub,
                        PreviewItemRole::Primary);
  }
  copyCreatureToPreview(previewTile, existing->getCreature(),
                        PreviewItemRole::ContextExisting);
  previewTile.replace_map_hooks = true;
  if (simoneReplacedAny) {
    previewTile.is_erase_preview = true;
  }
  return previewTile;
}

} // namespace

RawBrushPreviewProvider::PlacedItemTraits
RawBrushPreviewProvider::PlacedItemTraits::fromItemType(
    const Domain::ItemType &type) noexcept {
  return {
      .isGround = type.isGround(),
      .isFluidContainer = type.isFluidContainer(),
      .isSplash = type.isSplash(),
      .isOnTop = type.isOnTop(),
      .isOnBottom = type.isOnBottom(),
      .alwaysOnTopOrder = type.alwaysOnTopOrder(),
  };
}

RawBrushPreviewProvider::RawBrushPreviewProvider(
    uint32_t itemId, uint16_t subtype,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const Domain::IClientDataProvider *clientData,
    std::optional<PlacedItemTraits> fallbackTraits)
    : itemId_(itemId), subtype_(subtype), brushSettings_(brushSettings),
      map_(map), registry_(registry), clientData_(clientData),
      fallbackTraits_(fallbackTraits) {
  buildPreview();
}

bool RawBrushPreviewProvider::isActive() const { return itemId_ > 0; }

Domain::Position RawBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool RawBrushPreviewProvider::checkSettingsChanged() const {
  if (brushSettings_ &&
      brushSettings_->getRevision() != cachedSettingsRevision_) {
    return true;
  }
  if (map_ && map_->getRevision() != cachedMapRevision_) {
    return true;
  }
  return false;
}

void RawBrushPreviewProvider::prepareFootprint() {
  if (itemId_ == 0u) {
    return;
  }
  ensureFootprintMaskBuilt();
}

void RawBrushPreviewProvider::prepare() {
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  } else if (itemId_ != 0u) {
    ensureFootprintMaskBuilt();
  }
}

const std::vector<PreviewTileData> &RawBrushPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds RawBrushPreviewProvider::getBounds() const { return bounds_; }

PreviewStyle RawBrushPreviewProvider::getStyle() const {
  return PreviewStyle::Ghost;
}

std::optional<RawBrushPreviewProvider::PlacedItemTraits>
RawBrushPreviewProvider::resolvePlacedItemTraits() const noexcept {
  if (clientData_) {
    if (const auto *resolved =
            clientData_->getItemTypeByServerId(static_cast<uint16_t>(itemId_))) {
      return PlacedItemTraits::fromItemType(*resolved);
    }
    return std::nullopt;
  }
  return fallbackTraits_;
}

bool RawBrushPreviewProvider::isCursorDependent() const noexcept {
  if (!customPositions_.empty()) {
    return true;
  }
  if (!map_ || itemId_ == 0) {
    return false;
  }
  if (cachedOffsetCount_ <= kMaxSimulatedTiles) {
    return true;
  }
  if ((modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u) {
    return false;
  }
  const bool altActive =
      (modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
  const bool useLatchedAlt =
      latchedAltReplace_.has_value() && latchedAltReplace_->active;
  if (!altActive && !useLatchedAlt) {
    return false;
  }
  const auto traits = resolvePlacedItemTraits();
  return traits.has_value() && traits->isGround;
}

void RawBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    if (frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod &&
        customPositions_.empty()) {
      return;
    }
    if (frameCtx_.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod ||
        isCursorDependent()) {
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

void RawBrushPreviewProvider::updateFrameContext(
    const PreviewFrameContext &ctx) {
  const bool tierChanged = (ctx.detail_tier != frameCtx_.detail_tier);
  const bool vpChanged =
      ctx.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      (ctx.has_viewport != frameCtx_.has_viewport ||
       ctx.viewport_bounds != frameCtx_.viewport_bounds);
  frameCtx_ = ctx;
  if (tierChanged || vpChanged) {
    needsRegen_ = true;
  }
}

size_t RawBrushPreviewProvider::getEstimatedTileCount() const {
  if (!customPositions_.empty()) {
    return customPositions_.size();
  }
  if (!brushSettings_) {
    return 1u;
  }
  const auto fp = brushSettings_->getBrushFootprint();
  return static_cast<size_t>(std::max(1, fp.span_x)) *
         static_cast<size_t>(std::max(1, fp.span_y));
}

size_t RawBrushPreviewProvider::getEstimatedChunkCount() const {
  if (!customPositions_.empty()) {
    return std::max<size_t>(1u, customChunkCount_);
  }
  return brushSettings_
             ? estimateFootprintChunkCount(brushSettings_->getBrushFootprint(),
                                           anchor_)
             : 1u;
}

void RawBrushPreviewProvider::setCustomFootprintOverride(
    std::vector<Domain::Position> positions) {
  customPositions_ = std::move(positions);
  customChunkCount_ = countFootprintChunks(customPositions_);
  ++customPositionsRev_;
  needsRegen_ = true;
}

void RawBrushPreviewProvider::clearCustomFootprintOverride() {
  customPositions_.clear();
  customChunkCount_ = 0u;
  ++customPositionsRev_;
  needsRegen_ = true;
}

void RawBrushPreviewProvider::ensureFootprintMaskBuilt() {
  const uint64_t settingsRev =
      brushSettings_ ? brushSettings_->getRevision() : 0u;
  const bool customValid =
      customPositions_.empty() || (footprintCustomAnchor_ == anchor_);
  if (footprintMaskValid_ && footprintSettingsRev_ == settingsRev &&
      footprintCustomRev_ == customPositionsRev_ && customValid) {
    return;
  }

  cachedFootprintMask_.clear();
  if (!customPositions_.empty()) {
    for (const auto &p : customPositions_) {
      (void)cachedFootprintMask_.set(p.x - anchor_.x, p.y - anchor_.y,
                                     static_cast<int16_t>(p.z - anchor_.z));
    }
    footprintCustomAnchor_ = anchor_;
  } else if (brushSettings_) {
    stampBrushFootprintToMask(brushSettings_->getBrushFootprint(),
                              cachedFootprintMask_);
  } else {
    (void)cachedFootprintMask_.set(0, 0, 0);
  }

  footprintMaskValid_ = true;
  footprintSettingsRev_ = settingsRev;
  footprintCustomRev_ = customPositionsRev_;
}

std::optional<PreviewFootprintMaskView>
RawBrushPreviewProvider::getFootprintMask() const {
  if (itemId_ == 0u || !footprintMaskValid_ || cachedFootprintMask_.empty()) {
    return std::nullopt;
  }
  const bool isCtrlErase =
      (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u;
  return PreviewFootprintMaskView{
      .mask = &cachedFootprintMask_,
      .origin = anchor_,
      .is_world_space = false,
      .is_destructive = isCtrlErase,
      .is_invalid = false,
      .zone_color = isCtrlErase ? kCtrlEraseFootprintColor : 0u,
      .use_map_bounds = true,
  };
}

void RawBrushPreviewProvider::setLatchedAltReplace(
    std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
        state) {
  if (!altReplaceEquals(latchedAltReplace_, state)) {
    latchedAltReplace_ = state;
    needsRegen_ = true;
  }
}

void RawBrushPreviewProvider::regenerate() { buildPreview(); }

void RawBrushPreviewProvider::buildPreview() {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;
  cachedMapRevision_ = map_ ? map_->getRevision() : 0u;
  cachedSettingsRevision_ =
      brushSettings_ ? brushSettings_->getRevision() : 0u;
  if (++contentRevision_ == 0) {
    contentRevision_ = 1;
  }

  if (itemId_ == 0) {
    cachedOffsetCount_ = 0;
    return;
  }

  ensureFootprintMaskBuilt();
  if (frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod) {
    cachedOffsetCount_ = cachedFootprintMask_.tileCount();
    bounds_ = boundsFromTileMask(cachedFootprintMask_);
    return;
  }

  static constexpr std::array<std::pair<int, int>, 1> kSingleOffset{{{0, 0}}};
  std::vector<std::pair<int, int>> customOffsets;
  std::span<const std::pair<int, int>> offsets =
      brushSettings_ ? brushSettings_->getCachedOffsets()
                     : std::span<const std::pair<int, int>>(kSingleOffset);
  if (!customPositions_.empty()) {
    customOffsets.reserve(customPositions_.size());
    for (const auto &p : customPositions_) {
      customOffsets.emplace_back(p.x - anchor_.x, p.y - anchor_.y);
    }
    offsets = customOffsets;
  }

  cachedOffsetCount_ = offsets.size();

  const bool clipToViewport =
      frameCtx_.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      frameCtx_.has_viewport;
  const int32_t clipMinX = frameCtx_.viewport_bounds.min_x - 1;
  const int32_t clipMaxX = frameCtx_.viewport_bounds.max_x + 1;
  const int32_t clipMinY = frameCtx_.viewport_bounds.min_y - 1;
  const int32_t clipMaxY = frameCtx_.viewport_bounds.max_y + 1;

  const bool isCtrlErase =
      (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0;
  const bool altActive =
      (modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0;
  const bool useLatchedAlt =
      latchedAltReplace_.has_value() && latchedAltReplace_->active;
  const auto traits = resolvePlacedItemTraits();
  const bool isGroundItem = traits.has_value() && traits->isGround;
  const bool filterAltGround =
      !isCtrlErase && map_ != nullptr && isGroundItem &&
      (altActive || useLatchedAlt);

  ::MapEditor::Brushes::DrawContext::AltGroundReplaceState altReplace;
  ::MapEditor::Brushes::DrawContext filterCtx;
  if (filterAltGround) {
    altReplace = useLatchedAlt
                     ? *latchedAltReplace_
                     : ::MapEditor::Brushes::Types::captureAltGroundReplaceState(
                           registry_, map_->getTile(anchor_));
    filterCtx.modifiers = modifiers_ | ::MapEditor::Brushes::Modifiers::Alt;
    filterCtx.altReplace = &altReplace;
    filterCtx.brushRegistry = registry_;
  }

  const bool withinSimulationCap = offsets.size() <= kMaxSimulatedTiles;
  const bool rawLikeSimone =
      brushSettings_ ? brushSettings_->getRawLikeSimone() : true;
  const bool applyRawLikeSimone =
      !isCtrlErase && rawLikeSimone && !altActive && traits.has_value() &&
      traits->isSimoneReplaceable();
  const auto placedSub = placedExplicitSubtype(traits, subtype_);

  std::vector<KeptItem> keptItems;
  if (withinSimulationCap && map_ != nullptr) {
    keptItems.reserve(16);
  }
  tiles_.reserve(offsets.size());

  for (const auto &[dx, dy] : offsets) {
    const Domain::Position pos{anchor_.x + dx, anchor_.y + dy, anchor_.z};
    if (clipToViewport && (pos.x < clipMinX || pos.x > clipMaxX ||
                           pos.y < clipMinY || pos.y > clipMaxY)) {
      continue;
    }
    const Domain::Tile *existing =
        (map_ != nullptr && (filterAltGround || withinSimulationCap))
            ? map_->getTile(pos)
            : nullptr;

    if (isCtrlErase) {
      PreviewTileData tile =
          withinSimulationCap
              ? buildSimulatedEraseTile(dx, dy, existing, itemId_)
              : PreviewTileData(dx, dy, 0);
      if (!withinSimulationCap) {
        tile.zone_color = kCtrlEraseFootprintColor;
        tile.is_erase_footprint = true;
      }
      bounds_.expand(dx, dy, 0);
      tiles_.push_back(std::move(tile));
      continue;
    }

    if (filterAltGround) {
      if (existing) {
        if (::MapEditor::Brushes::Types::shouldSkipAltGroundPlacement(
                registry_, *existing, filterCtx)) {
          continue;
        }
      } else if (!altReplace.emptyOnly) {
        continue;
      }
    }

    if (withinSimulationCap && map_ != nullptr && traits.has_value()) {
      tiles_.push_back(buildSimulatedDrawTile(dx, dy, existing, itemId_,
                                              subtype_, traits,
                                              applyRawLikeSimone, clientData_,
                                              keptItems));
    } else {
      PreviewTileData tile(dx, dy, 0);
      tile.addItem(itemId_, subtype_, 0.0f, placedSub);
      tiles_.push_back(std::move(tile));
    }
    bounds_.expand(dx, dy, 0);
  }

  if (tiles_.empty() && !isCtrlErase && !filterAltGround) {
    PreviewTileData fallback(0, 0, 0);
    fallback.addItem(itemId_, subtype_, 0.0f, placedSub);
    tiles_.push_back(std::move(fallback));
    bounds_.expand(0, 0, 0);
  }
}

} // namespace Preview
} // namespace Services
} // namespace MapEditor
