#include "PreviewService.h"
#include "BrushPreviewFactory.h"
#include "Domain/Chunk.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "WallPushPullPreviewProvider.h"
namespace MapEditor::Services::Preview {

void stampBrushFootprintToMask(const ::MapEditor::Brushes::BrushFootprint &fp,
                               Domain::ChunkTileMask &out) {
  if (fp.shape == ::MapEditor::Brushes::BrushShape::Square) {
    for (int dy = fp.min_offset_y; dy <= fp.max_offset_y; ++dy) {
      (void)out.stampRowSpan(dy, fp.min_offset_x, fp.max_offset_x, 0);
    }
    return;
  }
  for (int dy = fp.min_offset_y; dy <= fp.max_offset_y; ++dy) {
    int runStart = fp.min_offset_x;
    bool inRun = false;
    for (int dx = fp.min_offset_x; dx <= fp.max_offset_x; ++dx) {
      const bool inside = fp.containsOffset(dx, dy);
      if (inside && !inRun) {
        runStart = dx;
        inRun = true;
      } else if (!inside && inRun) {
        (void)out.stampRowSpan(dy, runStart, dx - 1, 0);
        inRun = false;
      }
    }
    if (inRun) {
      (void)out.stampRowSpan(dy, runStart, fp.max_offset_x, 0);
    }
  }
}

size_t countFootprintChunks(std::span<const Domain::Position> positions) {
  if (positions.empty()) {
    return 0u;
  }
  Domain::ChunkTileMask mask;
  for (const auto &p : positions) {
    (void)mask.set(p);
  }
  return mask.chunkCount();
}

size_t estimateFootprintChunkCount(
    const ::MapEditor::Brushes::BrushFootprint &fp,
    const Domain::Position &anchor, int32_t borderPad) noexcept {
  const int32_t minCx =
      Domain::floorDivChunk(anchor.x + fp.min_offset_x - borderPad);
  const int32_t maxCx =
      Domain::floorDivChunk(anchor.x + fp.max_offset_x + borderPad);
  const int32_t minCy =
      Domain::floorDivChunk(anchor.y + fp.min_offset_y - borderPad);
  const int32_t maxCy =
      Domain::floorDivChunk(anchor.y + fp.max_offset_y + borderPad);
  return static_cast<size_t>(maxCx - minCx + 1) *
         static_cast<size_t>(maxCy - minCy + 1);
}

PreviewBounds boundsFromTileMask(const Domain::ChunkTileMask &mask) noexcept {
  if (mask.empty()) {
    return PreviewBounds{};
  }
  return PreviewBounds::fromRange(mask.getMinTile(), mask.getMaxTile());
}

// Static empty tiles for null provider case
const std::vector<PreviewTileData> PreviewService::EMPTY_TILES;

void PreviewService::setProvider(std::unique_ptr<IPreviewProvider> provider) {
    provider_ = std::move(provider);
    if (provider_ && frameContext_.has_value()) {
        provider_->updateFrameContext(*frameContext_);
    }
    if (++providerGeneration_ == 0) {
        providerGeneration_ = 1;
    }
}

void PreviewService::clearPreview() {
    provider_.reset();
    activeStrokeTracker_.endStroke();
    if (++providerGeneration_ == 0) {
        providerGeneration_ = 1;
    }
}

bool PreviewService::hasPreview() const {
    return provider_ && provider_->isActive();
}

const std::vector<PreviewTileData>& PreviewService::getPreviewTiles() const {
    if (provider_) {
        return provider_->getTiles();
    }
    return EMPTY_TILES;
}

Domain::Position PreviewService::getAnchorPosition() const {
    if (provider_) {
        return provider_->getAnchorPosition();
    }
    return Domain::Position{0, 0, 0};
}

PreviewBounds PreviewService::getBounds() const {
    if (provider_) {
        return provider_->getBounds();
    }
    return PreviewBounds::fromSingle();
}

PreviewStyle PreviewService::getStyle() const {
    if (provider_) {
        return provider_->getStyle();
    }
    return PreviewStyle::Ghost;
}

void PreviewService::updateCursor(const Domain::Position& cursor) {
    if (provider_) {
        provider_->updateCursorPosition(cursor);
    }
}

void PreviewService::updateFractional(float fracX, float fracY) {
    if (provider_) {
        provider_->updateFractionalPosition(fracX, fracY);
    }
}

void PreviewService::updateModifiers(uint32_t modifiers) {
    if (provider_) {
        provider_->updateModifiers(modifiers);
    }
}

void PreviewService::updateFrameContext(const PreviewFrameContext& ctx) {
    frameContext_ = ctx;
    if (provider_) {
        provider_->updateFrameContext(ctx);
    }
}

void PreviewService::prepare() {
    if (provider_) {
        provider_->prepare();
    }
}

void PreviewService::prepareFootprint() {
    if (provider_) {
        provider_->prepareFootprint();
    }
}

std::optional<PreviewFootprintMaskView> PreviewService::getFootprintMask() const {
    if (provider_) {
        return provider_->getFootprintMask();
    }
    return std::nullopt;
}

size_t PreviewService::getEstimatedTileCount() const {
    return provider_ ? provider_->getEstimatedTileCount() : 0u;
}

size_t PreviewService::getEstimatedChunkCount() const {
    return provider_ ? provider_->getEstimatedChunkCount() : 0u;
}

void PreviewService::regenerate() {
    if (provider_) {
        provider_->regenerate();
    }
}

void PreviewService::invalidate() {
    if (provider_) {
        provider_->invalidate();
    }
}

void PreviewService::rerollSeed() {
    if (provider_) {
        provider_->rerollSeed();
    }
}

bool PreviewService::stepSeedHistory(int delta) {
    return provider_ ? provider_->stepSeedHistory(delta) : false;
}

bool PreviewService::canStepSeedBack() const noexcept {
    return provider_ && provider_->canStepSeedBack();
}

bool PreviewService::applySeedState(uint32_t nonce, size_t variation) {
    return provider_ && provider_->applySeedState(nonce, variation);
}

void PreviewService::setLatchedAltReplace(
    std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState> state) {
    if (provider_) {
        provider_->setLatchedAltReplace(state);
    }
}

void PreviewService::setCustomFootprintOverride(std::vector<Domain::Position> positions) {
    if (provider_) {
        provider_->setCustomFootprintOverride(std::move(positions));
    }
}

void PreviewService::clearCustomFootprintOverride() {
    if (provider_) {
        provider_->clearCustomFootprintOverride();
    }
}

void PreviewService::setSpawnDragOverride(const Domain::Position &center,
                                          int radius) {
    if (provider_) {
        provider_->setSpawnDragOverride(center, radius);
    }
}

void PreviewService::clearSpawnDragOverride() {
    if (provider_) {
        provider_->clearSpawnDragOverride();
    }
}

bool PreviewService::installBrushPreview(
    const ::MapEditor::Brushes::BrushPreviewRequest &request) {
    BrushPreviewFactory factory;
    auto provider = factory.createProvider(
        request.brush, request.settings, request.map, request.registry,
        request.clientData);
    if (!provider) {
        clearPreview();
        return false;
    }
    if (request.doodadSeedState.has_value()) {
        provider->applySeedState(request.doodadSeedState->first,
                                 request.doodadSeedState->second);
    }
    setProvider(std::move(provider));
    return true;
}

bool PreviewService::updateWallPushPullPreview(
    const ::MapEditor::Brushes::WallPushPullPreviewSnapshot &snapshot,
    bool installIfAbsent) {
    if (provider_ && provider_->applyWallPushPullSnapshot(snapshot)) {
        return false;
    }
    if (!installIfAbsent) {
        return false;
    }
    auto newProvider = std::make_unique<WallPushPullPreviewProvider>();
    newProvider->setSnapshot(snapshot);
    setProvider(std::move(newProvider));
    return true;
}

void PreviewService::beginActiveStroke(
    ::MapEditor::Brushes::BrushType brushType, bool eraseMode,
    const Domain::ChunkedMap *map,
    const Domain::History::HistoryManager *history,
    const Domain::IClientDataProvider *clientData) {
    if (ActiveStrokeDiffTracker::supportsBrushType(brushType)) {
        activeStrokeTracker_.beginStroke(brushType, eraseMode, map, history,
                                         clientData);
    } else {
        activeStrokeTracker_.endStroke();
    }
}

void PreviewService::endActiveStroke() {
    activeStrokeTracker_.endStroke();
}

void PreviewService::markActiveStrokePaintedPosition(
    const Domain::Position &pos) {
    activeStrokeTracker_.markPaintedPosition(pos);
}

void PreviewService::setActiveStrokePaintedPositions(
    std::span<const Domain::Position> painted) {
    activeStrokeTracker_.setPaintedPositions(painted);
}

void PreviewService::notifyActiveStrokeTilesMutated(
    std::span<const Domain::Position> changedPositions,
    std::span<const Domain::Position> newlyPainted) {
    activeStrokeTracker_.onTilesMutated(changedPositions, newlyPainted);
}

void PreviewService::clearActiveStrokeTouchedPositions(
    std::span<const Domain::Position> positions) {
    activeStrokeTracker_.clearTouchedPositions(positions);
}

std::optional<uint32_t> PreviewService::getCurrentSeed() const {
    if (provider_) {
        return provider_->getCurrentSeed();
    }
    return std::nullopt;
}

uint64_t PreviewService::getContentRevision() const noexcept {
    if (!provider_) {
        return 0;
    }
    const uint64_t inner = provider_->getContentRevision();
    if (inner == 0) {
        return 0;
    }
    uint64_t h = (providerGeneration_ * 0x9E3779B97F4A7C15ULL) ^
                 (inner + 0xBF58476D1CE4E5B9ULL);
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBULL;
    h ^= h >> 31;
    return h == 0 ? 1u : h;
}

} // namespace MapEditor::Services::Preview
