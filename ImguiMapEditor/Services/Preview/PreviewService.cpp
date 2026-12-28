#include "PreviewService.h"
namespace MapEditor::Services::Preview {

// Static empty tiles for null provider case
const std::vector<PreviewTileData> PreviewService::EMPTY_TILES;

void PreviewService::setProvider(std::unique_ptr<IPreviewProvider> provider) {
    provider_ = std::move(provider);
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
