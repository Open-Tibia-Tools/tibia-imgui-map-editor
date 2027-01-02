#pragma once
#include "ActiveStrokeDiffTracker.h"
#include "Brushes/Core/BrushFootprintTypes.h"
#include "Brushes/Core/IPreviewSession.h"
#include "IPreviewProvider.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace MapEditor::Services::Preview {

/**
 * Shared DRY helpers for stamping BrushFootprint shapes into anchor-relative
 * Domain::ChunkTileMask caches and computing O(1) chunk-count estimates.
 */
void stampBrushFootprintToMask(const ::MapEditor::Brushes::BrushFootprint &fp,
                               Domain::ChunkTileMask &out);

[[nodiscard]] size_t
countFootprintChunks(std::span<const Domain::Position> positions);

[[nodiscard]] size_t
estimateFootprintChunkCount(const ::MapEditor::Brushes::BrushFootprint &fp,
                            const Domain::Position &anchor,
                            int32_t borderPad = 0) noexcept;

[[nodiscard]] PreviewBounds
boundsFromTileMask(const Domain::ChunkTileMask &mask) noexcept;

/**
 * Central service managing the active preview.
 * 
 * Only one preview can be active at a time (brush OR paste OR drag).
 * Owned by EditorSession, so each map tab has its own preview state.
 * 
 * Usage:
 *   PreviewService service;
 *   service.setProvider(std::make_unique<RawBrushPreviewProvider>(...));
 *   
 *   // Each frame:
 *   if (service.hasPreview()) {
 *       service.updateCursor(mousePos);
 *       renderer.render(service.getPreviewTiles(), ...);
 *   }
 */
class PreviewService : public ::MapEditor::Brushes::IPreviewSession {
public:
    PreviewService() = default;
    ~PreviewService() override = default;
    
    // Non-copyable, movable
    PreviewService(const PreviewService&) = delete;
    PreviewService& operator=(const PreviewService&) = delete;
    PreviewService(PreviewService&&) = default;
    PreviewService& operator=(PreviewService&&) = default;
    
    /**
     * Set the active preview provider.
     * Replaces any existing provider. Takes ownership.
     * @param provider New preview provider (may be nullptr to clear)
     */
    void setProvider(std::unique_ptr<IPreviewProvider> provider);
    
    /**
     * Clear the current preview.
     * Equivalent to setProvider(nullptr).
     */
    void clearPreview() noexcept override;
    
    /**
     * Check if a preview is currently active.
     * @return true if provider exists and is active
     */
    bool hasPreview() const;
    
    /**
     * Get preview tiles from active provider.
     * @return Reference to tiles, or empty vector if no provider
     */
    const std::vector<PreviewTileData>& getPreviewTiles() const;
    
    /**
     * Get anchor position from active provider.
     * @return Anchor position, or (0,0,0) if no provider
     */
    Domain::Position getAnchorPosition() const;
    
    /**
     * Get bounds from active provider.
     * @return Bounds, or single-tile bounds if no provider
     */
    PreviewBounds getBounds() const;
    
    /**
     * Get style from active provider.
     * @return Style, or Ghost if no provider
     */
    PreviewStyle getStyle() const;
    
    /**
     * Update cursor position on active provider.
     * No-op if no provider.
     * @param cursor World position of cursor
     */
    void updateCursor(const Domain::Position& cursor);

    /**
     * Update fractional position within tile for sub-tile precision.
     * @param fracX Horizontal fraction (0..1)
     * @param fracY Vertical fraction (0..1)
     */
    void updateFractional(float fracX, float fracY);

    /**
     * Update live keyboard modifier bitmask on active provider.
     */
    void updateModifiers(uint32_t modifiers);

    /**
     * Push per-frame zoom, resolved detail tier, and viewport tile bounds to
     * the active provider (retained across provider swaps).
     */
    void updateFrameContext(const PreviewFrameContext& ctx);

    /**
     * Synchronize active provider caches before const preview read queries.
     */
    void prepare();

    /**
     * Lightweight preparation of only the active provider's footprint mask.
     */
    void prepareFootprint();

    [[nodiscard]] PreviewFrameContext getFrameContext() const noexcept {
        return frameContext_.value_or(PreviewFrameContext{});
    }

    [[nodiscard]] std::optional<PreviewFootprintMaskView> getFootprintMask() const;
    [[nodiscard]] size_t getEstimatedTileCount() const;
    [[nodiscard]] size_t getEstimatedChunkCount() const;
    
    /**
     * Trigger regeneration on active provider.
     * Used when brush parameters change (size, shape).
     */
    void regenerate();

    /**
     * Invalidate active preview without changing any random nonce/seed.
     */
    void invalidate() override;

    /**
     * Advance the deterministic preview seed and trigger regeneration.
     */
    void rerollSeed() override;

    /**
     * Step deterministic preview seed history backwards (delta < 0) or forwards (delta > 0).
     */
    bool stepSeedHistory(int delta) override;

    /**
     * Check whether the active provider can step back to an earlier seed.
     */
    [[nodiscard]] bool canStepSeedBack() const noexcept override;

    bool applySeedState(uint32_t nonce, size_t variation) override;

    /**
     * Latch Alt-replace target state on active preview provider during strokes.
     */
    void setLatchedAltReplace(
        std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState> state) override;

    void setCustomFootprintOverride(std::vector<Domain::Position> positions) override;
    void clearCustomFootprintOverride() override;
    void setSpawnDragOverride(const Domain::Position &center,
                              int radius) override;
    void clearSpawnDragOverride() override;

    bool installBrushPreview(
        const ::MapEditor::Brushes::BrushPreviewRequest &request) override;
    bool updateWallPushPullPreview(
        const ::MapEditor::Brushes::WallPushPullPreviewSnapshot &snapshot,
        bool installIfAbsent) override;

    void beginActiveStroke(
        ::MapEditor::Brushes::BrushType brushType, bool eraseMode,
        const Domain::ChunkedMap *map,
        const Domain::History::HistoryManager *history,
        const Domain::IClientDataProvider *clientData) override;
    void endActiveStroke() override;
    void markActiveStrokePaintedPosition(const Domain::Position &pos) override;
    void setActiveStrokePaintedPositions(
        std::span<const Domain::Position> painted) override;
    void notifyActiveStrokeTilesMutated(
        std::span<const Domain::Position> changedPositions,
        std::span<const Domain::Position> newlyPainted = {}) override;
    void clearActiveStrokeTouchedPositions(
        std::span<const Domain::Position> positions) override;

    /**
     * Get the current deterministic seed from the active provider.
     * Providers that produce preview results deterministically from a seed
     * expose it here so placement code can reproduce the exact preview result.
     * @return Seed value, or std::nullopt if provider doesn't support it
     */
    std::optional<uint32_t> getCurrentSeed() const override;
    [[nodiscard]] uint64_t getContentRevision() const noexcept;
    [[nodiscard]] uint64_t getProviderGeneration() const noexcept {
        return providerGeneration_;
    }
    [[nodiscard]] bool isPasteOrDragPreview() const noexcept {
        return provider_ && provider_->isPasteOrDragPreview();
    }
    [[nodiscard]] bool isAnchorInvariantRigid() const noexcept {
        return provider_ && provider_->isAnchorInvariantRigid();
    }

    IPreviewProvider* getProvider() const noexcept { return provider_.get(); }

    [[nodiscard]] ActiveStrokeDiffTracker& getActiveStrokeTracker() noexcept {
        return activeStrokeTracker_;
    }
    [[nodiscard]] const ActiveStrokeDiffTracker&
    getActiveStrokeTracker() const noexcept {
        return activeStrokeTracker_;
    }

private:
    std::unique_ptr<IPreviewProvider> provider_;
    ActiveStrokeDiffTracker activeStrokeTracker_;
    std::optional<PreviewFrameContext> frameContext_;
    uint64_t providerGeneration_ = 1;
    
    // Empty tiles returned when no provider
    static const std::vector<PreviewTileData> EMPTY_TILES;
};

} // namespace MapEditor::Services::Preview
