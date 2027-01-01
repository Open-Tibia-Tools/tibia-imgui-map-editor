#pragma once
#include "Brushes/Core/IBrush.h"
#include "PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {
struct WallPushPullPreviewSnapshot;
} // namespace MapEditor::Brushes

namespace MapEditor::Services::Map {
struct WallPushPullPlan;
} // namespace MapEditor::Services::Map

namespace MapEditor::Services::Preview {

/**
 * Abstract interface for preview data providers.
 * 
 * Each provider generates preview tiles for a specific use case:
 * - RawBrushPreviewProvider: Single item RAW brush
 * - PastePreviewProvider: Copied tiles for paste operation  
 * - DragPreviewProvider: Selected items being dragged
 * 
 * Providers are owned by PreviewService and swapped as context changes.
 */
class IPreviewProvider {
public:
    virtual ~IPreviewProvider() = default;
    
    /**
     * Check if this provider has valid preview data.
     * @return true if getTiles() will return meaningful data
     */
    virtual bool isActive() const = 0;
    
    /**
     * Get the world position this preview is anchored to.
     * Usually the cursor/mouse tile position.
     * All tile positions in getTiles() are relative to this anchor.
     */
    virtual Domain::Position getAnchorPosition() const = 0;
    
    /**
     * Get all preview tiles.
     * Positions are relative to anchor (0,0,0 = anchor tile).
     * @return Const reference to vector of preview tiles
     */
    virtual const std::vector<PreviewTileData>& getTiles() const = 0;
    
    /**
     * Get bounding box of all preview tiles (for viewport culling).
     * Bounds are relative to anchor position.
     */
    virtual PreviewBounds getBounds() const = 0;
    
    /**
     * Update the cursor/anchor position.
     * Called every frame when mouse moves over viewport.
     * @param cursor New world position of cursor
     */
    virtual void updateCursorPosition(const Domain::Position& cursor) = 0;

    /**
     * Update the fractional position within the tile (0..1 range).
     * Used by wall brush preview for sub-tile alignment detection.
     * Default is no-op. Override to use.
     * @param fracX Horizontal fraction (0=left edge, 1=right edge)
     * @param fracY Vertical fraction (0=top edge, 1=bottom edge)
     */
    virtual void updateFractionalPosition(float fracX, float fracY) {}

    /**
     * Update keyboard modifier bitmask (Brushes::Modifiers).
     * Default is no-op. Override to reflect live Alt/Shift preview behavior.
     */
    virtual void updateModifiers(uint32_t modifiers) {}

    /**
     * Push per-frame zoom, detail tier, and viewport tile bounds before
     * calling prepare() / prepareFootprint(). Default is no-op.
     */
    virtual void updateFrameContext(const PreviewFrameContext & /*ctx*/) {}

    /**
     * Synchronize cached preview state (tiles, bounds, footprint mask,
     * revisions) with current cursor, modifiers, map revision, and settings.
     * Call before const read queries (getTiles(), getBounds(),
     * getFootprintMask(), getContentRevision()) after state changes.
     */
    virtual void prepare() {}

    /**
     * Lightweight preparation of the spatial footprint mask only (without
     * running full tile planning). Used by overlay passes that query
     * getFootprintMask().
     */
    virtual void prepareFootprint() {}

    /**
     * Optional cached spatial footprint bitmask for GPU tile-mask outlines,
     * zone/erase washes, and Modern perimeter rendering (0 B GPU upload on
     * cursor move for rigid / feathered / Paste / Drag footprints).
     */
    [[nodiscard]] virtual std::optional<PreviewFootprintMaskView>
    getFootprintMask() const {
        return std::nullopt;
    }

    /**
     * Fast O(1) estimates of preview footprint tiles and chunks so MapPanel can
     * resolve Core::RenderLodPolicy::resolvePreviewTier() before getTiles().
     */
    [[nodiscard]] virtual size_t getEstimatedTileCount() const { return 1u; }
    [[nodiscard]] virtual size_t getEstimatedChunkCount() const { return 1u; }

    /**
     * Get the preview style for rendering.
     * Default is Ghost (semi-transparent blue tint).
     */
    virtual PreviewStyle getStyle() const { return PreviewStyle::Ghost; }
    

    
    /**
     * Regenerate preview tiles if content depends on parameters.
     * Called when brush size/shape changes for example.
     */
    virtual void regenerate() {}

    /**
     * Mark preview dirty without changing any random nonce/seed.
     * Used when deterministic parameters (variation, thickness, direction) change.
     */
    virtual void invalidate() { regenerate(); }

    /**
     * Advance any deterministic randomization seed and refresh preview.
     */
    virtual void rerollSeed() { regenerate(); }

    /**
     * Step deterministic seed history backwards (delta < 0) or forwards (delta > 0).
     * @return true if the seed changed, false if already at the start of history.
     */
    virtual bool stepSeedHistory(int delta) {
        if (delta > 0) {
            rerollSeed();
            return true;
        }
        return false;
    }

    /**
     * Check whether stepping backwards in seed history is currently possible.
     */
    virtual bool canStepSeedBack() const noexcept { return false; }

    /**
     * Latch Alt-replace ground target during an active stroke or Shift+Alt drag.
     * Pass std::nullopt to return to live cursor-based Alt detection.
     */
    virtual void setLatchedAltReplace(
        std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState> state) {
        (void)state;
    }

    virtual void setCustomFootprintOverride(std::vector<Domain::Position> positions) {
        (void)positions;
    }
    virtual void clearCustomFootprintOverride() {}

    /**
     * Override spawn preview center and radius during a Shift+drag rect stroke.
     */
    virtual void setSpawnDragOverride(const Domain::Position & /*center*/,
                                      int /*radius*/) {}
    virtual void clearSpawnDragOverride() {}

    /**
     * Update an active wall push/pull preview plan in place.
     * @return true if this provider accepted and applied the plan.
     */
    virtual bool applyWallPushPullPlan(const Map::WallPushPullPlan & /*plan*/) {
        return false;
    }

    virtual bool applyWallPushPullSnapshot(
        const ::MapEditor::Brushes::WallPushPullPreviewSnapshot & /*snapshot*/) {
        return false;
    }

    /**
     * Synchronize deterministic preview seed and variation state for providers
     * backed by external seed history (e.g. DoodadBrushPreviewProvider).
     * @return true if the provider accepted and applied the state.
     */
    virtual bool applySeedState(uint32_t /*nonce*/, size_t /*variation*/) {
        return false;
    }

    /**
     * Get the current deterministic seed used by the preview.
     * Providers that use seeded randomness should return the seed
     * so that the placement operation produces the exact same result
     * as the preview.
     * @return Seed value, or std::nullopt if not applicable
     */
    virtual std::optional<uint32_t> getCurrentSeed() const { return std::nullopt; }

    /**
     * Monotonically increasing revision bumped whenever getTiles() content
     * changes. Return 0 if this provider does not track revisions.
     */
    virtual uint64_t getContentRevision() const noexcept { return 0; }

    /**
     * Returns true for Paste / Drag spatial-region previews (which use
     * PasteDragPreview styling and outer spatial-bounds perimeters in Modern).
     */
    virtual bool isPasteOrDragPreview() const noexcept { return false; }

    /**
     * Returns true when relative tile contents are invariant under cursor
     * translation (enables 0-rebuild rigid silhouette translation on move).
     */
    virtual bool isAnchorInvariantRigid() const noexcept { return false; }
};

} // namespace MapEditor::Services::Preview
