#include "PreviewService.h"
namespace MapEditor::Services::Preview {

// Static empty tiles for null provider case
const std::vector<PreviewTileData> PreviewService::EMPTY_TILES;

void PreviewService::setProvider(std::unique_ptr<IPreviewProvider> provider) {
    provider_ = std::move(provider);
}

void PreviewService::clearPreview() {
    provider_.reset();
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

} // namespace MapEditor::Services::Preview
